#!/usr/bin/env python3
"""Makes a data mod that adds a new map stage to the PC build (port/docs/new-maps.md). Everything in it is generated here: the terrain
(heights and terrain ids), the minimap, and the scenery models (a height-field mesh coloured by terrain id, walls, trees, forts, a sky).
It reads no game file and needs no disc.

    python port/tools/make_stage_mod.py --out <mods dir> [--stage 27] [--name NewStage27] [--mission y01] [--pointer local:0:19]

    --stage     the stage id the mod defines: 27 or 28 (free), or 23 to 26 (the retail game's unused stages)
    --mission   also point that mission at the stage ([mission.<story>.<n>] stage = <id>): y01 .. y23, s01 .. s22, j01 .. j11
    --pointer   the scenery piece the map's pointer (the hand, placement 19) comes from: a reference to a piece of the disc
                ("local:<stage>:<piece>"; the default is stage 0's pointer), read from the user's disc by the game, or "none"
    --seed      varies the hills and the forests

The mod (a folder under --out):

    <name>/mod.ini
    <name>/data/stage<id>.toml               [new_stage.<id>]: the scenery pieces, the bases, the placements; and the mission entry
    <name>/files/mapNNN_map_NNN.dat          the terrain (91 x 91 big-endian f32 heights, 90 x 90 terrain ids, 24 zero bytes)
    <name>/files/MAPNNNW.DAT                 the world file the game loads with every mission and never reads (103 zero vectors)
    <name>/files/Texture/MINIMAP.MRG/NNN.tpl the minimap: an appended record of the minimap archive (90 x 90 CMPR, one pixel per cell)
    <name>/stage<id>/*.dat                   the scenery: HSD archives in the format of the disc's scene archives

The layout of the map (world units; the map spans -1440..1440 in x and z, 32 units a terrain cell):
    base 0 (900, -900)  enemy headquarters, inside a walled compound (terrain 0x63) with one gate on its south side
    base 1 (-900, 900)  player headquarters
    base 2 (-780, -620) a fort below the mountains
    base 3 (720, 760)   a fort in the south-east
    a river (terrain 2) from north to south with a bridge for the road, forests (1), mountains (5) and foothills (4), fields (16)
Yugi's first mission (y01) has four bases with these owners (0 enemy, 1 player, 2 and 3 neutral), so --mission y01 plays on it as is.
"""
import argparse
import math
import os
import struct
import sys

CELLS = 90
VERTS = 91
CELL = 32.0
ORIGIN = -1440.0

ROAD, FOREST, WATER, WASTE, MOUNTAIN, FIELD, WALL = 0, 1, 2, 4, 5, 16, 0x63

COLOURS = {
    ROAD: (192, 168, 118),
    FOREST: (52, 104, 44),
    WATER: (56, 104, 176),
    WASTE: (156, 128, 86),
    MOUNTAIN: (132, 122, 112),
    FIELD: (108, 156, 70),
    WALL: (112, 108, 102),
}

BASES = [  # world x, z, radius (x 10 units), node type (picks the base arena and the defence tier: handbook 4.6)
    (900.0, -900.0, 13, 5),
    (-900.0, 900.0, 13, 5),
    (-780.0, -620.0, 8, 3),
    (720.0, 760.0, 8, 6),
]
BASE_TEXTS = [  # the bases' names and descriptions on the map (base.<n>.name / .desc; without them a base is "Base <n + 1>")
    ("Iron Keep", "The enemy's stronghold behind its walls.\nTake it to win."),
    ("River Camp", "Our camp by the river."),
    ("Western Mill", "A mill on the western fields."),
    ("Forest Watch", "A watch post in the eastern woods."),
]


def world(i):
    return ORIGIN + CELL * i


def smooth(t):
    t = max(0.0, min(1.0, t))
    return t * t * (3 - 2 * t)


def dist_seg(px, pz, ax, az, bx, bz):
    dx, dz = bx - ax, bz - az
    t = ((px - ax) * dx + (pz - az) * dz) / (dx * dx + dz * dz)
    t = max(0.0, min(1.0, t))
    return math.hypot(px - (ax + t * dx), pz - (az + t * dz))


def hash01(a, b, seed):
    h = (a * 73856093) ^ (b * 19349663) ^ (seed * 83492791)
    h = (h ^ (h >> 13)) * 1274126177 & 0xFFFFFFFF
    return (h & 0xFFFF) / 65535.0


# ---- the terrain ------------------------------------------------------------------------------------------------------

ROAD_PATH = [(-900.0, 900.0), (-420.0, 520.0), (60.0, 180.0), (470.0, -160.0), (670.0, -500.0), (900.0, -900.0)]
ROAD_BRANCHES = [[(-420.0, 520.0), (-640.0, -60.0), (-780.0, -620.0)], [(60.0, 180.0), (420.0, 520.0), (720.0, 760.0)]]
WALL_SOUTH_Z = -500.0          # the compound's south wall (cells whose centre is within half a cell of it)
WALL_WEST_X = 300.0            # its west wall
GATE = (608.0, 736.0)          # the gate in the south wall (x range)


def river_x(z):
    return 40.0 + 110.0 * math.sin(z / 330.0) - 0.06 * z


def make_terrain(seed):
    s = seed * 0.37
    h = [[0.0] * VERTS for _ in range(VERTS)]
    for gz in range(VERTS):
        for gx in range(VERTS):
            x, z = world(gx), world(gz)
            v = 16.0 * math.sin(x / 170.0 + s) * math.cos(z / 210.0 - s) + 9.0 * math.sin((x + z) / 260.0 + 2 * s)
            v += 230.0 * math.exp(-((x + 320.0) ** 2 + (z + 920.0) ** 2) / (2 * 250.0 ** 2))
            v += 150.0 * math.exp(-((x + 860.0) ** 2 + (z + 1180.0) ** 2) / (2 * 200.0 ** 2))
            v += 80.0 * math.exp(-((x - 260.0) ** 2 + (z - 1080.0) ** 2) / (2 * 240.0 ** 2))
            # the river valley
            d = abs(x - river_x(z))
            v = -4.0 + (v + 4.0) * smooth((d - 40.0) / 120.0) if d < 160.0 else v
            h[gz][gx] = v
    # flat ground at the bases and on the road
    for bx, bz, r, _ in BASES:
        cx, cz = int((bx - ORIGIN) / CELL), int((bz - ORIGIN) / CELL)
        h0 = max(h[cz][cx], 2.0)
        for gz in range(VERTS):
            for gx in range(VERTS):
                d = math.hypot(world(gx) - bx, world(gz) - bz)
                if d < 260.0:
                    h[gz][gx] = h0 + (h[gz][gx] - h0) * smooth((d - 150.0) / 110.0)
    paths = [ROAD_PATH] + ROAD_BRANCHES
    for gz in range(VERTS):
        for gx in range(VERTS):
            x, z = world(gx), world(gz)
            d = min(dist_seg(x, z, *p[i], *p[i + 1]) for p in paths for i in range(len(p) - 1))
            if d < 90.0:
                target = max(h[gz][gx], 3.0) if abs(x - river_x(z)) < 60.0 else h[gz][gx]  # the bridge stays above the water
                flat = min(h[gz][gx], 40.0) if abs(x - river_x(z)) >= 60.0 else target
                h[gz][gx] = flat + (h[gz][gx] - flat) * smooth((d - 30.0) / 60.0)
    # terrain ids per cell
    ids = [[FIELD] * CELLS for _ in range(CELLS)]
    for cz in range(CELLS):
        for cx in range(CELLS):
            x, z = world(cx) + 16.0, world(cz) + 16.0
            hc = (h[cz][cx] + h[cz][cx + 1] + h[cz + 1][cx] + h[cz + 1][cx + 1]) / 4.0
            road = min(dist_seg(x, z, *p[i], *p[i + 1]) for p in paths for i in range(len(p) - 1)) < 26.0
            near_base = min(math.hypot(x - bx, z - bz) for bx, bz, _, _ in BASES) < 150.0
            t = FIELD
            if hc > 120.0:
                t = MOUNTAIN
            elif hc > 64.0:
                t = WASTE
            else:
                f = math.sin(x / 95.0 + 1.3 + s) * math.cos(z / 115.0 - 0.7) + 0.55 * math.sin(x / 47.0 - s) * math.sin(z / 53.0 + s)
                if f > 0.62 or math.hypot(x - 560.0, z - 260.0) < 170.0 or math.hypot(x + 300.0, z - 1100.0) < 140.0:
                    t = FOREST
            if abs(x - river_x(z)) < 48.0:
                t = WATER
            if road:
                t = ROAD
            if near_base:
                t = FIELD
            ids[cz][cx] = t
    # the walled compound around the enemy headquarters: a south wall with a gate and a west wall (one cell thick)
    for cz in range(CELLS):
        for cx in range(CELLS):
            x, z = world(cx) + 16.0, world(cz) + 16.0
            south = abs(z - WALL_SOUTH_Z) <= 16.0 and x >= WALL_WEST_X - 16.0 and not (GATE[0] <= x <= GATE[1])
            west = abs(x - WALL_WEST_X) <= 16.0 and z <= WALL_SOUTH_Z + 16.0
            if south or west:
                ids[cz][cx] = WALL
    return h, ids


def terrain_file(h, ids):
    out = bytearray()
    for gz in range(VERTS):
        for gx in range(VERTS):
            out += struct.pack('>f', h[gz][gx])
    for cz in range(CELLS):
        out += bytes(ids[cz])
    out += bytes(24)
    assert len(out) == 0xA120
    return bytes(out)


def world_file():
    return bytes(1236)  # 103 vectors; the game loads the file with every mission into a buffer nothing reads (handbook 5.1)


# ---- colours ------------------------------------------------------------------------------------------------------------

def cell_colour(ids, h, cx, cz, seed):
    t = ids[cz][cx]
    r, g, b = COLOURS.get(t, COLOURS[FIELD])
    hc = (h[cz][cx] + h[cz][cx + 1] + h[cz + 1][cx] + h[cz + 1][cx + 1]) / 4.0
    k = 0.92 + 0.12 * hash01(cx, cz, seed)
    if t in (MOUNTAIN, WASTE):
        k *= 0.9 + min(hc, 240.0) / 800.0
    if t == MOUNTAIN and hc > 190.0:
        r, g, b = 228, 228, 232  # snow on the peaks
    return tuple(max(0, min(255, int(c * k))) for c in (r, g, b))


# ---- the minimap: a TPL with one 90 x 90 CMPR image (the layout of the disc's minimap records) ----------------------------------

def rgb565(c):
    r, g, b = c
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def from565(v):
    return ((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31


def cmpr_block(px):
    """One 4 x 4 DXT1 block (GameCube order: big-endian colours, two bits a pixel from the high bits)."""
    lum = [0.3 * p[0] + 0.59 * p[1] + 0.11 * p[2] for p in px]
    a, b = px[lum.index(max(lum))], px[lum.index(min(lum))]
    c0, c1 = rgb565(a), rgb565(b)
    if c0 < c1:
        c0, c1 = c1, c0
    if c0 == c1:
        return struct.pack('>HH', c0, c1) + bytes(4)  # one colour: index 0 everywhere (c0 == c1 is the 3-colour mode, index 0 is c0)
    p0, p1 = from565(c0), from565(c1)
    pal = [p0, p1, tuple((2 * x + y) // 3 for x, y in zip(p0, p1)), tuple((x + 2 * y) // 3 for x, y in zip(p0, p1))]
    rows = bytearray()
    for r in range(4):
        byte = 0
        for c in range(4):
            p = px[r * 4 + c]
            best = min(range(4), key=lambda i: sum((p[k] - pal[i][k]) ** 2 for k in range(3)))
            byte |= best << (6 - 2 * c)
        rows.append(byte)
    return struct.pack('>HH', c0, c1) + bytes(rows)


def minimap_tpl(ids, h, seed):
    img = [[(0, 0, 0)] * 96 for _ in range(96)]
    for cz in range(CELLS):
        for cx in range(CELLS):
            img[cz][cx] = cell_colour(ids, h, cx, cz, seed)  # pixel row = the cell row in z, column = x (as the disc's minimaps)
    data = bytearray()
    for by in range(0, 96, 8):
        for bx in range(0, 96, 8):
            for sb in range(4):
                sx, sy = bx + (sb & 1) * 4, by + (sb >> 1) * 4
                data += cmpr_block([img[sy + r][sx + c] for r in range(4) for c in range(4)])
    head = struct.pack('>III', 0x0020AF30, 1, 0xC) + struct.pack('>II', 0x14, 0)
    head += struct.pack('>HHIIIIIIfBBBB', CELLS, CELLS, 14, 0x40, 0, 0, 1, 1, 0.0, 0, 0, 0, 0)
    head += bytes(0x40 - len(head))
    out = head + data
    assert len(out) == 0x1240
    return out


# ---- HSD archives (handbook 5.1.1, 2.2): scene_data -> model set -> joint -> DObj -> MObj and PObjs ----------------------------------

GX_VA_POS, GX_VA_NRM, GX_VA_CLR0 = 9, 10, 11
GX_INDEX16 = 3
GX_F32, GX_RGBA8 = 4, 5
GX_QUADS, GX_TRIANGLES = 0x80, 0x90

JOBJ_LIGHTING, JOBJ_OPA, JOBJ_ROOT_OPA = 0x80, 0x40000, 0x10000000
RENDER_DIFFUSE, RENDER_VERTEX, RENDER_ALPHA_MAT = 0x4, 0x2, 0x2000


class Hsd:
    """Builds the data block of an archive and its relocation table; objects are written bottom-up, so every pointer is known."""

    def __init__(self):
        self.d = bytearray()
        self.rel = []

    def align(self, n):
        while len(self.d) % n:
            self.d.append(0)

    def blob(self, b, align=32):
        self.align(align)
        o = len(self.d)
        self.d += b
        return o

    def obj(self, fmt, vals, ptrs=(), align=4):
        """Packs a struct; `ptrs` are the byte offsets inside it of pointer fields whose value (a data offset) is not None."""
        self.align(align)
        o = len(self.d)
        clean = [0 if v is None else v for v in vals]
        self.d += struct.pack('>' + fmt, *clean)
        for field_off, v in ptrs:
            if v is not None:
                self.rel.append(o + field_off)
        return o

    def finish(self, scene_data):
        self.align(4)
        data = bytes(self.d)
        rel = sorted(set(self.rel))
        strings = b'scene_data\0'
        body = data + b''.join(struct.pack('>I', r) for r in rel) + struct.pack('>II', scene_data, 0) + strings
        size = 0x20 + len(body)
        head = struct.pack('>5I', size, len(data), len(rel), 1, 0) + bytes(12)
        return head + body


def add_pobj(w, positions, normals, colours, prims, next_pobj=None):
    """positions/normals: lists of (x, y, z); colours: (r, g, b, a); prims: list of (op, [(pi, ni, ci), ...])."""
    pos = w.blob(b''.join(struct.pack('>3f', *p) for p in positions))
    nrm = w.blob(b''.join(struct.pack('>3f', *n) for n in normals))
    clr = w.blob(bytes(c for col in colours for c in col))
    dl = bytearray()
    for op, verts in prims:
        for k in range(0, len(verts), 0xFFF0 - (0xFFF0 % (4 if op == GX_QUADS else 3))):
            chunk = verts[k:k + 0xFFF0 - (0xFFF0 % (4 if op == GX_QUADS else 3))]
            dl += struct.pack('>BH', op, len(chunk))
            for pi, ni, ci in chunk:
                dl += struct.pack('>HHH', pi, ni, ci)
    while len(dl) % 32:
        dl.append(0)
    disp = w.blob(bytes(dl))
    # the vertex descriptors (0x18 bytes each), ended by GX_VA_NULL
    w.align(4)
    vd = len(w.d)
    for attr, cnt, comp, stride, arr in ((GX_VA_POS, 1, GX_F32, 12, pos), (GX_VA_NRM, 0, GX_F32, 12, nrm), (GX_VA_CLR0, 1, GX_RGBA8, 4, clr)):
        w.obj('IIIIBxHI', (attr, GX_INDEX16, cnt, comp, 0, stride, arr), ptrs=((0x14, arr),))
    w.obj('IIIIBxHI', (0xFF, 0, 0, 0, 0, 0, 0))
    return w.obj('IIIHHII', (0, next_pobj, vd, 0, len(dl) // 32, disp, 0), ptrs=((4, next_pobj), (8, vd), (0x10, disp)))


def archive(pobj_builders, ambient=0x80, scale=(1.0, 1.0, 1.0)):
    """One joint with one DObj whose PObjs the builders add (each builder(w, next) returns its PObj's offset). The material is lit, its
    diffuse colour comes from the vertices (RENDER_DIFFUSE | RENDER_DIFFUSE_VTX); `ambient` is the material's ambient grey."""
    w = Hsd()
    nxt = None
    for b in reversed(pobj_builders):
        nxt = b(w, nxt)
    mat = w.obj('4s4s4sff', (bytes((ambient, ambient, ambient, 0xFF)), bytes((0xFF, 0xFF, 0xFF, 0xFF)), bytes((0xFF, 0xFF, 0xFF, 0xFF)), 1.0, 50.0))
    rm = RENDER_DIFFUSE | RENDER_VERTEX | RENDER_ALPHA_MAT
    mobj = w.obj('IIIIII', (0, rm, 0, mat, 0, 0), ptrs=((0x0C, mat),))
    dobj = w.obj('IIII', (0, None, mobj, nxt), ptrs=((8, mobj), (0x0C, nxt)))
    flags = JOBJ_ROOT_OPA | JOBJ_OPA | JOBJ_LIGHTING
    joint = w.obj('IIIII3f3f3fII', (0, flags, None, None, dobj, 0.0, 0.0, 0.0) + tuple(scale) + (0.0, 0.0, 0.0, 0, 0), ptrs=((0x10, dobj),))
    mset = w.obj('IIII', (joint, 0, 0, 0), ptrs=((0, joint),))
    models = w.obj('II', (mset, 0), ptrs=((0, mset),))
    sd = w.obj('IIII', (models, 0, 0, 0), ptrs=((0, models),))
    return w.finish(sd)


def norm(v):
    l = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) or 1.0
    return (v[0] / l, v[1] / l, v[2] / l)


# Model space: the map scales the scenery slots by 2 (map_enter: model_set_scale(0x14..0x26, 2)), so a model unit is two world units.
def ground_pobj(h, ids, seed):
    def build(w, nxt):
        pos = [(world(gx) / 2.0, h[gz][gx] / 2.0, world(gz) / 2.0) for gz in range(VERTS) for gx in range(VERTS)]
        nrm = []
        for gz in range(VERTS):
            for gx in range(VERTS):
                # the slope of the height field (the same in model units: x, z and the heights are all halved)
                sx = (h[gz][min(gx + 1, 90)] - h[gz][max(gx - 1, 0)]) / (CELL * (min(gx + 1, 90) - max(gx - 1, 0)))
                sz = (h[min(gz + 1, 90)][gx] - h[max(gz - 1, 0)][gx]) / (CELL * (min(gz + 1, 90) - max(gz - 1, 0)))
                nrm.append(norm((-sx, 1.0, -sz)))
        col = [cell_colour(ids, h, cx, cz, seed) + (255,) for cz in range(CELLS) for cx in range(CELLS)]
        verts = []
        for cz in range(CELLS):
            for cx in range(CELLS):
                c = cz * CELLS + cx
                # (gx, gz) first and (gx+1, gz+1) third: the quad's diagonal is the one map_terrain_at interpolates over
                for gx, gz in ((cx, cz), (cx + 1, cz), (cx + 1, cz + 1), (cx, cz + 1)):
                    v = gz * VERTS + gx
                    verts.append((v, v, c))
        return add_pobj(w, pos, nrm, col, [(GX_QUADS, verts)], nxt)
    return build


FACES = [((0, 1, 0), (0, 4, 5, 1)), ((0, 0, -1), (0, 1, 2, 3)), ((1, 0, 0), (1, 5, 6, 2)), ((0, 0, 1), (5, 4, 7, 6)), ((-1, 0, 0), (4, 0, 3, 7))]


def box(pos, x0, x1, y0, y1, z0, z1):
    """The 8 corners (top 0-1-5-4 at y1, bottom 3-2-6-7 at y0) and the 5 visible faces of a box as quads (top and four sides)."""
    base = len(pos)
    pos += [(x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0), (x0, y1, z1), (x1, y1, z1), (x1, y0, z1), (x0, y0, z1)]
    return [(n, [base + i for i in q]) for n, q in FACES]


def blocks_pobj(boxes, colours):
    """boxes: list of ((x0, x1, y0, y1, z0, z1), top colour index, side colour index) in model units."""
    def build(w, nxt):
        pos, verts = [], []
        normals = [norm(n) for n, _ in FACES]
        for (x0, x1, y0, y1, z0, z1), top, side in boxes:
            for fi, (n, quad) in enumerate(box(pos, x0, x1, y0, y1, z0, z1)):
                for v in quad:
                    verts.append((v, fi, top if fi == 0 else side))
        return add_pobj(w, pos, normals, colours, [(GX_QUADS, verts)], nxt)
    return build


def pyramids_pobj(items, colours):
    """items: list of (cx, cz, half, y0, y1, colour index) in model units: a four-sided pyramid (a tree, a roof)."""
    def build(w, nxt):
        pos, nrm, verts = [], [], []
        for cx, cz, half, y0, y1, ci in items:
            b = len(pos)
            pos += [(cx - half, y0, cz - half), (cx + half, y0, cz - half), (cx + half, y0, cz + half), (cx - half, y0, cz + half), (cx, y1, cz)]
            for a, c in ((0, 1), (1, 2), (2, 3), (3, 0)):
                pa, pc, pt = pos[b + a], pos[b + c], pos[b + 4]
                u = (pc[0] - pa[0], pc[1] - pa[1], pc[2] - pa[2])
                v = (pt[0] - pa[0], pt[1] - pa[1], pt[2] - pa[2])
                n = norm((u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]))
                if n[1] < 0:
                    n = (-n[0], -n[1], -n[2])
                nrm.append(n)
                verts += [(b + a, len(nrm) - 1, ci), (b + c, len(nrm) - 1, ci), (b + 4, len(nrm) - 1, ci + 1)]
        return add_pobj(w, pos, nrm, colours, [(GX_TRIANGLES, verts)], nxt)
    return build


def ground_archive(h, ids, seed):
    walls = []
    trees = []
    for cz in range(CELLS):
        for cx in range(CELLS):
            x0, z0 = world(cx) / 2.0, world(cz) / 2.0
            top = max(h[cz][cx], h[cz][cx + 1], h[cz + 1][cx], h[cz + 1][cx + 1]) / 2.0
            low = min(h[cz][cx], h[cz][cx + 1], h[cz + 1][cx], h[cz + 1][cx + 1]) / 2.0
            if ids[cz][cx] == WALL:
                walls.append(((x0, x0 + 16.0, low - 2.0, top + 22.0, z0, z0 + 16.0), 0, 1))
            elif ids[cz][cx] == FOREST and hash01(cx, cz, seed + 7) < 0.8:
                jx = (hash01(cx, cz, seed + 1) - 0.5) * 6.0
                jz = (hash01(cx, cz, seed + 2) - 0.5) * 6.0
                tall = 14.0 + 8.0 * hash01(cx, cz, seed + 3)
                trees.append((x0 + 8.0 + jx, z0 + 8.0 + jz, 5.0, low, low + tall, 0))
    wall_colours = [(150, 144, 134, 255), (108, 102, 96, 255)]
    tree_colours = [(30, 74, 30, 255), (70, 128, 56, 255)]
    return archive([ground_pobj(h, ids, seed), blocks_pobj(walls, wall_colours), pyramids_pobj(trees, tree_colours)])


def fort_archive(size):
    """A base: a square curtain wall with four corner towers, and a keep with a roof (model units, at the base's position)."""
    s = size
    boxes = []
    t = 0.12 * s  # wall thickness
    hgt = 0.35 * s
    for x0, x1, z0, z1 in ((-s, s, -s, -s + t), (-s, s, s - t, s), (-s, -s + t, -s, s), (s - t, s, -s, s)):
        boxes.append(((x0, x1, -2.0, hgt, z0, z1), 0, 1))
    for sx in (-1, 1):
        for sz in (-1, 1):
            c = 0.18 * s
            boxes.append(((sx * s - c, sx * s + c, -2.0, hgt * 1.6, sz * s - c, sz * s + c), 0, 1))
    k = 0.38 * s
    boxes.append(((-k, k, -2.0, hgt * 2.2, -k, k), 0, 1))
    colours = [(196, 186, 164, 255), (150, 140, 122, 255)]
    roof_colours = [(140, 52, 36, 255), (186, 82, 54, 255)]
    roofs = [(0.0, 0.0, k * 1.15, hgt * 2.2, hgt * 3.4, 0)]
    for sx in (-1, 1):
        for sz in (-1, 1):
            roofs.append((sx * s, sz * s, 0.24 * s, hgt * 1.6, hgt * 2.3, 0))
    return archive([blocks_pobj(boxes, colours), pyramids_pobj(roofs, roof_colours)])


def sky_archive():
    """A flattened dome round the map, coloured from the horizon to the zenith (the map has no sky without one). It is lit like the rest
    (the HSD material path without lighting gave black here), with a white ambient and its normals pointing inward, so the stage's light
    keys colour it: brighter by day, darker at night."""
    def build(w, nxt):
        rings, segs = 10, 24
        pos, nrm, col = [], [], []
        for r in range(rings + 1):
            a = -0.7 + r / rings * (math.pi / 2 + 0.7)  # from below the horizon (the view past the map's edge looks down) to the zenith
            y = -300.0 + 1700.0 * math.sin(a)
            rad = 3600.0 * math.cos(a) + 1.0
            for s in range(segs):
                b = s / segs * 2 * math.pi
                pos.append((rad * math.cos(b), y, rad * math.sin(b)))
                nrm.append(norm((-math.cos(b) * math.cos(a), -math.sin(a), -math.sin(b) * math.cos(a))))
            t = max(0.0, a) / (math.pi / 2)
            col.append((int(236 - 116 * t), int(242 - 72 * t), int(252 - 16 * t), 255))
        verts = []
        for r in range(rings):
            for s in range(segs):
                a0, a1 = r * segs + s, r * segs + (s + 1) % segs
                b0, b1 = a0 + segs, a1 + segs
                verts += [(a0, a0, r), (b0, b0, r + 1), (b1, b1, r + 1), (a1, a1, r)]
        return add_pobj(w, pos, nrm, col, [(GX_QUADS, verts)], nxt)
    return archive([build], ambient=0xFF)


# ---- the mod ------------------------------------------------------------------------------------------------------------

MISSION_COUNTS = {'y': 23, 's': 22, 'j': 11}


def parse_mission(text):
    if len(text) != 3 or text[0] not in 'ysj' or not text[1:].isdigit():
        raise SystemExit('--mission: y01 .. y23, s01 .. s22 or j01 .. j11')
    n = int(text[1:])
    if not 1 <= n <= MISSION_COUNTS[text[0]]:
        raise SystemExit('--mission: %s has missions 1 to %d' % (text[0], MISSION_COUNTS[text[0]]))
    return 'ysj'.index(text[0]), n - 1


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--out', required=True, help='the mods folder to write the mod into')
    ap.add_argument('--stage', type=int, default=27)
    ap.add_argument('--name', default=None)
    ap.add_argument('--mission', default=None)
    ap.add_argument('--pointer', default='local:0:19')
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    if not 23 <= a.stage <= 28:
        raise SystemExit('--stage: 27 or 28 (free), or 23 to 26 (the unused retail stages)')
    name = a.name or 'NewStage%d' % a.stage
    mod = os.path.join(a.out, name)
    sid = a.stage
    h, ids = make_terrain(a.seed)

    write(os.path.join(mod, 'mod.ini'), ('name = New stage %d\nauthor = make_stage_mod.py\nversion = 1.0\n'
                                         'description = A generated map: its own terrain, minimap and scenery (stage %d).\n' % (sid, sid)).encode())
    write(os.path.join(mod, 'files', 'map%03d_map_%03d.dat' % (sid, sid)), terrain_file(h, ids))
    write(os.path.join(mod, 'files', 'MAP%03dW.DAT' % sid), world_file())
    write(os.path.join(mod, 'files', 'Texture', 'MINIMAP.MRG', '%03d.tpl' % sid), minimap_tpl(ids, h, a.seed))
    sdir = 'stage%d' % sid
    write(os.path.join(mod, sdir, 'ground.dat'), ground_archive(h, ids, a.seed))
    write(os.path.join(mod, sdir, 'sky.dat'), sky_archive())
    write(os.path.join(mod, sdir, 'fort_large.dat'), fort_archive(44.0))
    write(os.path.join(mod, sdir, 'fort_small.dat'), fort_archive(28.0))

    t = ['# Made by port/tools/make_stage_mod.py (seed %d): a new map stage, all of it generated.' % a.seed,
         '# port/docs/new-maps.md describes every entry.',
         '',
         '[new_stage.%d]' % sid,
         'donor = 0                              # lights and fog of the three times of day: stage 0\'s, from the disc\'s table',
         'scenery.0 = "%s/ground.dat"        # the terrain mesh, its walls and trees (slot 0x14)' % sdir,
         'scenery.9 = "%s/sky.dat"           # the sky (slot 0x1D, the time-of-day model)' % sdir]
    for i in range(len(BASES)):
        t.append('scenery.%d = "%s/%s"   # base %d (the map moves slot 0x%X to the base)' % (10 + i, sdir, 'fort_large.dat' if BASES[i][2] >= 12 else 'fort_small.dat', i,
                                                                                         0x1E + i))
    if a.pointer != 'none':
        t.append('scenery.19 = "%s"            # the map\'s pointer, read from the disc (nothing of it is in the mod)' % a.pointer)
    t += ['place.9.flags_f = 0                    # the sky without fog',
          'place.19.flags_e = 0                   # the pointer: the map shows and moves it itself (as the retail stages)',
          'place.19.flags_f = 0']
    for i in range(len(BASES), 8):
        t.append('base.%d.type = 255                     # no base %d' % (i, i))
    for i, (bx, bz, r, typ) in enumerate(BASES):
        cx, cz = int((bx - ORIGIN) / CELL), int((bz - ORIGIN) / CELL)
        y = h[cz][cx]
        t.append('base.%d.x = %.1f\nbase.%d.y = %.2f\nbase.%d.z = %.1f\nbase.%d.radius = %d\nbase.%d.type = %d\nbase.%d.heading = 0'
                 % (i, bx / 2.0, i, y, i, bz / 2.0, i, r, i, typ, i))
        if i < len(BASE_TEXTS):
            name, desc = BASE_TEXTS[i]
            t.append('base.%d.name = "%s"\nbase.%d.desc = "%s"' % (i, name, i, desc.replace('\n', '\\n')))
    t.append('')
    if a.mission:
        story, n = parse_mission(a.mission)
        t += ['[mission.%d.%d]' % (story, n), 'stage = %d                             # %s is played on this map' % (sid, a.mission), '']
    write(os.path.join(mod, 'data', 'stage%d.toml' % sid), '\n'.join(t).encode())
    print('wrote %s (stage %d%s)' % (mod, sid, ', mission %s' % a.mission if a.mission else ''))
    cnt = {}
    for row in ids:
        for v in row:
            cnt[v] = cnt.get(v, 0) + 1
    print('terrain ids (cells):', {k: cnt[k] for k in sorted(cnt)})


if __name__ == '__main__':
    main()
