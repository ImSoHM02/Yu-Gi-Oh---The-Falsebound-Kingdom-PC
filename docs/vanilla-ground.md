# Vanilla grounds: the retail recipe, texture references and stages started from a retail one (2026-11-01, lane VGROUND)

State: the ground of every retail map stage is now understood well enough to generate a new one that looks like the game's own (the
recipe below, checked against the disc). On the PC a mod's own scene archive can take a texture slot's pixels **from the disc**
(texture references), so a generated ground can wear a retail stage's tile atlas without a single disc pixel in the mod. And a new stage
(23-28) can **start as a retail stage** by reference (`vanilla = <stage>`): its terrain, world file, minimap, scenery and base texts,
with the mod's changes on top.

Game facts (what the pieces are, the mesh, the material, the tile rule) are in the handbook, `decomp/docs/game-engine.md` 4.6, "How a stage's
ground is built". This file adds what a generator needs beyond them, the PC formats, the checks and the tests.

Related: [new-maps.md](new-maps.md) (what a stage is made of, `[new_stage.<id>]`), [props.md](props.md) (disc assets placed by hand),
[model-archives.md](model-archives.md) (how HSD archives are converted at load), [mods.md](mods.md) (the mod loader).

## Part 1: the recipe

Measured with read-only scratch scripts (`<scratch>/work/vground/tools/`: `disc.py` and `hsd.py` read the ISO, `fit.py` fits the rule per
stage, `rebuild_check.py` rebuilds a stage and compares). Nothing decoded is kept in the repository.

### The pieces of each stage

| Stage | Ground (5) | Forest (6) | Sea (1, 3) + surf (0) | River (2, 4) | Walls (7) | Bridges (8) | Sky (9) |
|---|---|---|---|---|---|---|---|
| 0 | yes | yes | yes | | | | yes |
| 1, 2, 5, 9, 12, 18, 20, 22 | yes | yes | | | | | yes |
| 3 | yes | yes | yes | | yes | | yes |
| 4 | yes | yes | yes | | | | yes |
| 6, 19, 21 | yes | | | | | | yes |
| 7 | yes | yes | | yes | yes | yes | yes |
| 8 | yes | yes | | yes | | | yes |
| 10, 15 | yes | | yes | | | | yes |
| 11 | yes | yes | | yes | | yes | yes |
| 13 | yes | yes | yes (a lake, down to y = -98) | yes | | yes | yes |
| 14 | yes | yes | | yes | yes | yes | yes |
| 16, 17 | corridor models (10 and 14 meshes) | corridor details | | | | | their own sky |

Pieces 10-17 are the base models and 19 the pointer on every stage (handbook 4.6). Piece numbers are placement numbers.

### The ground mesh

* **Grid:** vertex (r, c), r and c 0..90, at (x, y, z) = (-720 + 16c, h[r][c] / 2, -720 + 16r) in model units (the map's scale 2 makes it
  world units -1440..1440, and y = h, the terrain file's height). A cell (r, c) is the quad of vertices (r, c), (r, c + 1), (r + 1, c + 1),
  (r + 1, c): north-west, north-east, south-east, south-west.
* **Heights:** exact on the disc (the floats of h / 2) on 19 of the 21 textured stages; stages 18 and 22 differ by -1.5 to 3 model units
  (their terrain was stepped after the ground was made), and the last row of 0 and 15 by 1.0.
* **Which cells:** every cell but the water cells (id 2); stage 13 keeps its lake's cells (square 13). On the sea stages (0, 3, 4, 10,
  13, 15) extra polygons extend the land into the water: the shore vertices are moved off the grid into the water cells and sunk to
  y = -0.1 (the sea layers are at -0.1 and -0.2), rounding the coast. Those are hand work: not part of the rule.
* **Primitives:** one PObj, a quad list (and a few triangles), indexed `f32` positions, normals, and TEX0 and TEX1 coordinates from one
  UV array (TEX1's entries first, then TEX0's corner entries), all `GX_INDEX16`. Normals: per vertex.
* **Vertex jitter:** a few hundred vertices per stage are off the grid by up to 0.01 (the modelling tool); harmless.

### TEX0: picking a square per cell

The rule is in the handbook (corner materials by majority, ties by a per-stage priority, the square that fits the four corners). What a
generator needs on top:

* **The per-stage parameters** (from `fit.py`, checked on every grid vertex):

| Stage | Plain squares (id: square) | Forest counts as | Water counts as | Priority (ties) | Vertices the rule matches |
|---|---|---|---|---|---|
| 0 | 0: 8, 1: 31, 4: 10, 5: 25, 16: 9 | field | wasteland | mountain > field > road; field > wasteland | 99.73% |
| 1 | 0: 8, 1: 31, 5: 25, 16: 9 | field | not counted | mountain > field > road | 99.86% |
| 2 | 0: 8, 1: 31, 5: 25, 15: 27, 16: 9 | field | | id 15 > mountain > field > road | 99.89% |
| 3 | 0: 8, 1: 31, 4: 10, 5: 25, 15: 27, 16: 9 | field | not counted | mountain > field; id 15 > field > road; field > wasteland | 99.84% |
| 4 | 0: 8, 1: 31, 4: 21, 15: 27, 16: 9 | field | wasteland | wasteland > field > road; id 15 > wasteland | 99.80% |
| 5, 20 | 0: 8, 1: 31, 4: 10, 5: 25, 15: 27, 16: 9 | field | | mountain > id 15 > wasteland > field > road | 99.95% |
| 6, 19 | 5: 25, 15: 27 | (none) | | mountain > id 15 | 99.99%, 99.96% |
| 7 | 0: 8, 1: 31, 5: 25, 16: 9, 17: 2 | field | | field > road > id 17; mountain > field | 99.77% |
| 8 | 0: 8, 1: 31, 5: 25, 16: 9 | field | | mountain > field > road | 99.88% |
| 9 | 0: 8, 1: 31, 5: 25, 16: 9 | field | | mountain > field > road | 99.90% |
| 10 | 0: 8, 4: 10, 5: 25, 15: 27, 16: 9 | (none) | not counted | mountain > id 15 > wasteland > field > road | 99.54% |
| 11 | 0: 8, 1: 31, 5: 25, 16: 9 | field | | mountain > field > road | 99.79% |
| 12, 18, 22 | 1: 31, 15: 8, 16: 9 | field | | field > id 15 | 99.95%, 99.94% |
| 13 | 0: 8, 1: 31, 2: 13, 5: 25, 16: 9, 17: 2 | field | not counted | field > road > id 17; field > id 3; mountain > field | 99.52% |
| 14 | 0: 8, 1: 31, 5: 25, 16: 9 | field | | mountain > field > road | 99.85% |
| 15 | 0: 8, 4: 10, 5: 25, 15: 27 | (none) | not counted | id 15 > road; mountain > id 15; id 15 > wasteland | 99.87% |
| 21 | 0: 8, 5: 25 | (none) | | mountain > road | 99.94% |

  A pair a stage never ties is free (the generator orders it by the stage's other pairs, then by id). Stages 16 and 17 have no tiles.
* **The tile table:** for a corner pattern (NW, NE, SE, SW materials) the square and rotation the stage uses most (`tilemap.py`; each
  stage uses 14 to 57 patterns). A generator should take a source stage's table, then fall back to: any square of the atlas whose
  corners (classified by colour against the plain squares, `imgcorners.py`) match the pattern in some rotation; else the plain square
  of the pattern's most common material. Patterns the retail stages never show (a chessboard of two materials, three materials in one
  cell, a pair the atlas has no transition for, such as road against mountain on stage 0) take the fallback and look blocky there: a
  painter should avoid them, or the toolkit should warn.
* **Rotations:** four, `orient[k]` = the image corner (0 top-left, 1 top-right, 2 bottom-right, 3 bottom-left) at cell corner k (NW, NE,
  SE, SW). The base rotation (plain squares) is (3, 2, 1, 0): the image's top-left at the south-west corner, so the image's v runs
  against z, like TEX1's. The others are (0, 3, 2, 1), (1, 0, 3, 2) and (2, 1, 0, 3). Stage 20 is stage 5 mirrored (its rotations are
  the mirror images).
* **UVs:** each square corner's (u, v) is a fixed value per stage and corner, an inset of 0.3 to 2.7 texels inside the square (stage 3:
  u from 128c + 0.5 to 128c + 126.5 of 1024, v from 128r + 1.5 to 128r + 127.5 of 512, on every cell). A generator copies the source
  stage's values (most common per square corner, `vgen.py uv_table`).

### TEX1: the overview, and how the two combine

Both TObjs: `TEX_LIGHTMAP_DIFFUSE | TEX_COLORMAP_BLEND` (0x30010); TEX0 blending 1.0, TEX1 0.5; so the lit diffuse colour is
0.5 x tile + 0.5 x overview. TEX1's UV per vertex is (u, v) = ((x + 720) / 1440, (720 - z) / 1440) and its TObj (scale (1, -1, 1),
translation (0, 1, 0), repeat 1 x 1, clamp) samples t = 1 - v: the 256 x 256 image's row is z, its column x (north at the top, like the
minimap), 2.84 pixels a cell. The overview is half the colour, so it decides much of the look: it must follow the terrain.

What the retail overviews hold (against the tiles rendered and box-filtered to 256 x 256: mean difference about 18 of 255 on stage 3, so
they are paintings over the same colours): the tile colours softly blurred; forests much darker (the canopy's shadow); the sea painted
as sand; a black footprint under each base (a disc, a square or the building's outline). A generator can get close with: the tiles
rendered at 256 x 256 and blurred by about 2 pixels; forest cells darkened (about x 0.45); water cells as the beach material; and a dark
spot of the base's radius at each base.

### The forest piece

A canopy mesh over the forest cells at about h / 2 + 8 model units, with a skirt of 2-unit vertical quads round its outline (the
trunk strip). Planar UVs over the whole map (u = (x + 720) / 1440), the canopy texture repeated 30 x 30 and a second one 4 x 4, both
`COLORMAP_BLEND` like the ground's (blending 1.0 and 0.5); the trunk strip 128 x 64 repeated once along each quad. A generator: raise the
forest cells' grid vertices (those whose four cells are all forest) by 8 model units, keep the outline vertices at the ground, add the
skirt; textures by reference to the source stage's piece 6 (its images 0, 1 and 2). Approximate: the retail canopy is a modelled mesh
whose outline is cut between grid points.

### Water (2026-11-01, follow-up: the river's look and its motion)

**What gives the water its colour.** Each water layer colours itself: its material's diffuse colour, lit by the stage's lights, with its
ripple textures on top. Nothing blue lies under it.
* A **river** (pieces 2 and 4) has 128 x 128 **I8** (grey) ripple textures over diffuse 0x4C6666 (piece 2) and 0x404033 (piece 4). So a
  retail river is a grey-brown band of sparkling ripples, not blue. The retail minimap paints it the same: stage 7's river cells
  average (111, 105, 95). The overview paints the bed under it grey-brown: (84, 75, 67) on stage 7.
* A **sea** (pieces 1 and 3) is blue-green because piece 3's ripples are **CMPR** (coloured) textures added to 0x4C6666. Nothing lies
  under the sea: water cells have no ground.
* The ground under a river shows only at the banks, where piece 4's mask fades it: the overview's grey-brown bed and the ground tile there.
* The brightness follows the stage's lights. The generated river on stage 27, taken with stage 3's lights, was about 17 levels brighter
  than stage 7's river. With stage 7's lights, the river's middle measures (98, 95, 82) against stage 7's own (99, 97, 82).

**The river's two layers** (stage 7; both at y = -1, joint `ROOT_XLU | XLU | LIGHTING`, rendermode 0x60002075 = `XLU | NO_ZUPDATE |
ALPHA_MAT | TEX0 | TEX1 | TEX2 | DIFFUSE | CONSTANT`, normals (0, 1, 0)):

| | Piece 2 (the ripples, added) | Piece 4 (the water body) |
|---|---|---|
| mesh | a strip of 5 columns across the river (west bank, quarter, middle, quarter, east bank), one row of quads per 16 units of z, 59 model units wide | a strip of 2 columns (the banks), one quad per 16 units of z, 59 units wide |
| TEX0 | ripples (I8, mipmapped), `0x30010` (diffuse lightmap, BLEND), blending 1.0, repeat 2 x 2, translation (0.8, 0.8); UV u = 0 .. 1 across, v = 1 - (z + 720) / 64 (one period every 32 units along) | ripples (I8, mipmapped), `0x70010` (ADD), repeat 2 x 21, translation (-1.267, 1.267); UV planar: u = (-x - 210) / 171.6, v = (z + 720) / 1440 |
| TEX1 | ripples, `0x40010` (MODULATE), blending 0.5, repeat 2 x 2, translation (0, 1); the same UVs | ripples, `0x70010` (ADD), repeat 2 x 20, translation (-0.467, -0.467); UV the mirror (1 - u, 1 - v) |
| TEX2 | a 64 x 64 I8 mask, `0x40010` (MODULATE), clamp; UV (0.016 .. 0.234, v) with v = 0.734 at the banks, 0.266 at the quarters, 0.016 in the middle: the ripples fade to about a quarter at the banks | the mask as alpha, `0x330010` (alpha MODULATE), blending 0.0, clamp; UV u alternating 0.994 / 0.756 by row, v = 0.997 at the west bank and 0.504 at the east bank: the east bank fades |
| material | diffuse 0x4C6666, alpha 0.9999; PE description `19 00 00 00 01 01 01 05 03 07 00 07`: blend ONE + ONE (added to what is under it), z compare LEQUAL | diffuse 0x404033, alpha 0.999, no PE description (the usual alpha blend) |
| animation | 480 frames, looped: TEX0 translation u and v from 0.3 to 0.8; TEX1 translation v from 0 to 1 | 14,400 frames, looped: TEX0 translation u from -1.3 to -0.3, v from 1.3 to 0.3, rotation Y held at pi; TEX1 translation u and v from -0.5 to 0.5 |

**The sea and the surf** (stage 0, the same on 3, 4, 10, 13 and 15): piece 1 (y = -0.1) has two I8 ripple textures, repeats 21 and 20, diffuse
0x4C6666, the additive PE, and scrolls over 14,400 frames: TEX0 translation u 0.3 to 1.3 and v -0.3 to -1.3, TEX1 u and v -0.5 to 0.5.
Piece 3 (y = -0.2) has two CMPR ripple textures with `COLORMAP_ADD` and a 64 x 64 I8 at the third UV set. Over the same 14,400 frames
its TEX0 goes u -1.3 to -0.3 and v 1.3 to 0.3, and its TEX1 goes u and v -0.5 to 1.5. The surf (piece 0, y = 0.05, three meshes along the
coast) scrolls over 480 frames: TEX0 u and v 0 to 1, TEX1 u 0 to 1 and v 0 to -1, TEX2 (the foam band) u 0.33 to 2.33, 0 to 2 and 0.67 to
2.67 on the three meshes. These looks need no fix, because the generator makes no sea yet. A generated sea takes the same layers, by
reference to a sea stage's pieces 1, 3 and 0.

**The animation's layout** (what the generator writes, `make_vground_mods.py` `matanim_list`): the model set's `matanim` is a one-entry
list of `HSD_MatAnimJointDesc` (child 0, next 0, `matanim`). Its `HSD_MatAnimDesc` (one per DObj: next 0, `aobjdesc` 0, `texanim`,
`renderanim` 0) leads to one `HSD_TexAnimDesc` per texture (next, `id` = the TObj's texture map 0..2, `aobjdesc`, no image or palette
table). Each `HSD_AObjDesc` has flags `0x20000000` (loop), the end frame, and the track list. Each track is an `HSD_FObjDesc`: next,
length, start frame 0, the type (`HSD_A_T_TRAU` 2, `TRAV` 3, `SCAU` 4, `SCAV` 5, `ROTX`-`ROTZ` 6-8, `BLEND` 9), frac 0 (floats). Its key
stream (fobj.c) holds, per key, `op | (count - 1) << 4` (CON 1, LIN 2), a little-endian `f32` and the wait in frames as a 7-bit varint.
A scroll is two keys: `LIN start, wait = end frame` then `LIN end, wait 0`. The retail streams pack the same keys in fixed point (frac
`0x87`, `0x2D`, `0x4E` ...). The generator decodes them from the source piece (`matanim2.py`) and writes them as floats, with the same
values. The scenery slot plays the first animation set with frames, one frame per tick (30 a second), looping at its end frame:
`PORT_SCENE_ANIM_TRACE=1` prints each slot's frame once a second on the map.

### The shapes of rivers, coasts, surf and forests (2026-11-01, lane TKVSHAPES)

Measured on the disc with read-only scratch scripts (`<scratch>/work/tkvshapes/tools/`: `mesh.py` lists a piece's polygons, `plot.py`
draws pieces over the terrain cells, `river_sections.py`, `river_width.py`, `river_edt.py`, `coast.py`, `shorefit.py`, `forestfit.py`,
`forestedge.py`, `topdown.py` renders a ground's tiles from above). Distances are in cells (16 model units).

**Rivers** (pieces 2 and 4 of stages 7, 8, 11, 13, 14):
* A river is a strip along a **smooth centre line**, with one cross-section about every cell along it (spacing 13 to 19 model units,
  mean 16 to 17) and each section **across the centre line** (67 to 90 degrees to it, most within 10 degrees of square), not along a grid
  row. The centre line turns at most 6 degrees a section on stage 7 (13 degrees on 8 and 14).
* The strip is centred on the river cells (ids 3, 17): its centre lies within 2.5 to 4 model units of the middle of the cells across it
  (stage 13, with a lake, 7). It is **narrower than the river cells**: 0.82 x the width of the river cells measured as twice the distance
  from the centre to the nearest cell that is not river (stage 7: strip 3.6 cells, cells 4.5; 11: 4.3 and 5.2; 14: 3.1 and 4.0). So the
  ground of the outer river cells shows at the banks (grass, under the faded bank).
* **Forks** (stages 8 and 11): the arms end in sections near the meeting point; their bank lines meet at shared corner vertices, and the
  gap between the three end sections is closed with a handful of triangles (a fan; their UVs are hand-made: piece 4's mask v 0.50 to 1.0,
  piece 2's ripples arbitrary). Nothing in the grid shows there.
* Piece 4's TEX0 and TEX1 UVs are planar on every stage: u runs 0 to 1 over the river's own x extent (stage 7: (-x - 210) / 171.6; stage
  11: 1 / 918 a unit), v = (z + 720) / 1440, TEX1 the mirror. Piece 2's ripples run u 0 to 1 across the strip and v along it.

**Coasts** (stages 0, 3, 4, 10, 13, 15; the land cells are every cell that is not water, id 2):
* Each coast has four lines parallel to a **smooth shoreline**: line 0 is the shoreline itself, lines 1, 2 and 3 lie 1, 2 and 3 cells
  further out (stage 4: 1.3, 2.6 and 3.8). The shoreline touches the land cells' outer corners and bridges the notches between them: from
  0 to 0.9 cells off the land cells' edge, median 0.4 to 0.6.
* That shoreline is, within a tenth of a cell, the contour of the land cells blurred (a Gaussian of 1 cell) at the level 0.3: the
  contour's distance to the retail line 0, median and 90th percentile, is 0.12 / 0.29 cells on stage 0, 0.13 / 0.50 on 3, 0.13 / 0.30 on 4
  and 0.13 / 0.37 on 15, and lines 1 to 3 are its offsets 1, 2 and 3 cells out (0.10 to 0.18 median, stage 4 wider as said). A threshold
  of 0.5 (the cells' own edge) is 4 times further off.
* **The ground** (piece 5) goes past the land cells to line 1: polygons from the land cells' stair edge to line 0 at y = 0 and on to line
  1 at y = -0.1 (the off-grid vertices: at y = 0 they lie 0 to 0.8 cells out, median 0.56; at y = -0.1 0.9 to 1.9, median 1.25).
* **The sea** (pieces 1 and 3) is a 16-unit grid over the water whose inner edge is cut along line 1 (its off-grid vertices 0.9 to 1.9
  cells out, median 1.3): the sea and the sunk ground meet there. Its normals are all straight up and it has no vertex colours; its
  third UV set on piece 3 (the 64 x 64 I8, `0x30000` with blending 0) changes nothing.
* **The surf** (piece 0) is a strip of three quads across, from line 0 to line 3, one quad about every 18 to 19 units along (12 to 29),
  triangulated at sharp turns, at y = 0.05. TEX0 to TEX2 take one UV set: u = 1 - line / 3, v in thirds along the coast (a third more per
  quad). The fourth set reads a 64 x 64 I8 mask as alpha (`0x330010`): v = 1.0 on line 0, 0.0 on line 1, 0.26 (stage 0) or 0.66 (3, 4) on
  line 2 and 1.0 on line 3, u 0.008 / 0.229 by quad along. Its material is a lighter teal (diffuse 0x738C80), translucent.
* **Why the sea is lighter near the shore and darker further out:** the sea's own layers are uniform. The surf's teal layer over them
  is masked to be transparent on the shoreline, strongest one cell out and fading to nothing at three cells, with the foam band
  added on top. Near the shore the sunk sand shows under the surf; past line 1 only the sea's diffuse 0x4C6666 with its ripples.

**Forests** (piece 6): the canopy's outline (the trunk skirt) is a smooth curve slightly inside the forest cells: within 0.11 to 0.20
cells (median) of the contour of the forest cells blurred by 1 cell at the level 0.55 to 0.6 (0.13 to 0.35 for the level 0.5). Retail
forests are ringed by field: on the 13 forest stages only 64 forest cells (12 on stage 12, mostly id 15) of 18,500 touch a cell of
another material, and those show the forest square too.

**Diagonal borders.** The tile rule gives smooth diagonals on its own (a road drawn at 45 degrees shows the convex and concave squares
in turn, and their painted edges meet). The notches seen on the first generated stages are at **roads painted against forest cells**:
a forest cell always shows the forest floor (31), so the road cell's transition into field meets a square with no transition, along a
hard edge, and the canopy's outline, lying inside the forest cells, leaves it in view. Retail never paints a road against a forest.

**What the toolkit makes of it** (its Stages tab and `fk_stage`, branch `tk-vshapes`; the toolkit's own `STAGES.md` has the user's side):
* *Rivers:* the river cells smoothed (blurred by 0.7 cells, cut at 0.5) and thinned to their middle line, split into lines between forks
  and free ends (short spurs pruned, lines that meet two by two joined), each smoothed (a Gaussian of the larger of 1.5 cells and the
  half-width) and resampled a cell apart; half-width 0.82 x the distance to the nearest non-river ground. Sections square to the line;
  at a fork each arm is cut back until its banks clear its neighbours' (w / tan(a / 2)) and a fan from the fork's middle closes the
  gap (bank vertices bank values, the middle the masks' middle values). Piece 4's planar UVs over the river's own x extent, as retail.
  A river ending on the map (a road painted across it) narrows over its last two sections. Carve river beds lowers the grid points
  along the smooth line (8 units below the banks over the strip, rising to the banks 0.6 cells past its edge); the overview paints the
  bed under the strip.
* *Coasts:* the shore field above (land blurred by 1 cell, cut at 0.3, signed distance in cells at the grid points, land points never
  above 0). Each water cell with a point under 1 is ground: its two triangles cut along the field's 1 line, y = 0 on the shoreline
  falling to -0.1 at 1, its corners' materials carried out from the nearest land. The sea covers what is beyond 1 (whole quads, cut
  triangles along the line). The surf: the field's 0 contour chained, resampled every 18 to 19 units (closed coasts a multiple of six
  quads), lines 1 to 3 found by climbing the field from each point (stopping where it stops rising, so the lines never cross in a bay),
  three quads across with retail's UVs and mask.
* *Forests:* the canopy cut at 0.57 of the forest cells blurred by 1 cell (a point among four forest cells always inside); the overview's
  canopy shadow under the same outline. A forest cell next to another material than the one forests count as takes that transition.
* *Curves* (branch `tk-paint`): roads, rivers and coasts can be drawn as smooth lines (a centripetal Catmull-Rom spline through the
  modder's points; coasts are closed shapes of water or land) instead of painted. Their cells are derived (a road's and a river's by width,
  4-connected; a coast's by the cells whose middle lies inside) and sit over the painted cells (coasts, islands, rivers, roads on top; a
  painted wall stays). A river curve is its own line of the river network: its drawn middle line resampled a cell apart, the half-width
  the drawn water's (the cells reach 1 / 0.82 of it, as retail), its cells left out of the skeleton; a river ending on another splits that
  one into a fork; a mouth in the sea keeps its width. A coast curve makes the shore field the exact signed distance to the drawn line near
  it (the cells' blurred field elsewhere), so line 0 is the drawn shoreline and lines 1 to 3 its offsets; land cells may poke past it.
  Measured (`paint_test.py`): the strip's sections on the drawn line (within 0.01 cells) and square to it, the water as wide as drawn,
  the surf's line 0 within 0.05 cells of the drawn coast (90th percentile).
* Measured on a test stage (`vground_test.py`): a 45-degree river's sections lie within 15 degrees of square to it and turn with it; a
  3-cell river's strip is 39 units wide; a fork is one mesh with a fan; the surf's u takes 1, 2/3, 1/3, 0; over a stair of single cells
  95% of the shoreline's turns are under 12 degrees and none of its points sit on grid points.

### Beaches and bridges (2026-11-01, lane TKBEACH)

Measured on the disc with read-only scratch scripts (`<scratch>/work/tkbeach/tools/`: `beach.py` and `beach2.py` count the terrain ids and
the ground's squares by distance from the water, `minimap.py` reads the minimap colours per id, `bridge.py` and `bridge2.py` list piece 8's
joints and meshes with the cells, heights and river vertices under each bridge, `crossings.py` finds every crossing). Distances in cells.

**Beaches** (the sea stages 0, 3, 4, 10, 15; stage 13's lake has none):
* **A beach is wasteland cells (id 4)**, not a kind of its own and not a look: the ground shows the wasteland's sand square (10) and its
  transitions into field (5, 13, 21; on stage 15, which has no field, into id 15: 3, 11, 16). Every id-4 cell of these five stages lies
  within 5 cells of the water: wasteland exists there only as beach. So a beach plays as wasteland: a battle on it is fought in arena 4
  (the desert dunes) with the wasteland terrain for the traits, and it moves units like any open cell (only the wall id stops them).
* **The minimap** paints the beach pale sand: (178, 169, 137) on stage 3, (190, 180, 149) on 0, (211, 196, 166) on 10, against field at
  about (71, 72, 46).
* **The band** (share of id 4 among land cells by distance from the nearest water cell's middle): 92 to 100% at 1 (the coastal cells; 74%
  on stage 15), 61 to 87% at 2, 15 to 48% at 2.5, 10 to 30% at 3, 0 to 10% at 3.5. Walked straight inland from each coastal cell the band
  is 1 to 5 cells deep, most often 2 or 3 (mean 2.6 on stage 3, 2.1 on 10, 2.9 on 0 with a few up to 10); on stage 15 1 to 7 and uneven.
  Its inner edge wanders: hand-painted, not a fixed offset of the shore.
* **Not every coast has one.** Stages 0, 3 and 10 have sand on 98 to 100% of their coastal cells; stage 15 on 76% (the rest id 15); stage 4
  only a one-cell band on half its coast, and there its look comes mostly from the tile rule, which counts water as wasteland on stages 0
  and 4 (the field cells by the sea show the sand transitions 5, 13, 21). Stage 13's lake shore is field to the water.
* The beach meets only plain ground inland (field, or id 15), never a road or a forest.

**Bridges** (piece 8 of stages 7, 11, 13 and 14; eight bridges):
* **One bridge is one joint with two meshes**: the deck (85 vertices, a 256 x 128 CMPR plank texture and a 128 x 128 one repeated 4 x 2,
  rendermode 0x2035) and its sides (180 to 190 vertices, a 128 x 128 CMPR, rendermode 0x2015), diffuse 0xB3B3B3, lit like the ground.
  Stage 14's piece is a single bridge (its root joint carries the meshes); stages 7 and 11 hold two bridges as two joints, stage 13 three.
  The meshes are the same model everywhere: in its joint's space 90.2 model units long (local x) by 50 wide (local z), y -1.5 to 0.83 (the
  deck's top 0.83 over the joint, the posts down to -1.5), its middle at (-89.65, 466.6) of the joint, which places it with a translation.
* **Size and turn.** At the map's scale 2 a bridge is 180 world units long and 100 wide. Every retail bridge crosses its river square: the
  river runs across the deck's long axis. Stage 11's second bridge is turned 90 degrees and stretched 1.25 along its length (joint scale
  (1.25, 1, 1)); stage 13's are modelled 1.5, 1.0 and 1.25 long. The length covers the river strip and about a cell of bank on each side
  (stage 7: strip 3.6 cells, 115 units; bridge 180).
* **Height.** The joint stands at the banks' height: on stage 7 the banks are at height 0 and the joint at y 0; on stage 13 the banks are
  at 4 (world) and the deck is modelled 2 model units higher. The river bed under it is the usual -4 to -8.
* **The cells under it** are id 17 (`0x11`), a band three cells wide (the deck is 100 units) across the river and one cell past the river
  cells on each side about half the time; the river cells elsewhere are id 3. Each id-17 component is exactly one bridge (stage 7: 2,
  11: 2, 13: 3, 14: 1; stage 8, whose river no road crosses, has no 17 and no bridge piece). The game treats 17 as 3 everywhere (the map's
  `map_terrain_at` reads 0x11 as 3; the minimap paints them as the river, (111, 103, 91) on stage 7), so a bridge cell is a river cell for
  every rule: the battle there is arena 3.
* **The river runs on under the bridge.** Pieces 2 and 4 keep their strip through every bridge box (stage 7: 56 to 57 ripple vertices and
  16 water-body vertices under each deck, at y -1); the ground under a bridge is the river's.
* **Roads end at the banks.** The road cells stop at the id-17 band (stage 7: three road cells on each side); some bridges have no road
  cells beside them at all (stage 14's, two of 13's).
* **Units cross rivers anywhere.** The walk check (`move_blocked`) stops a unit only on the wall id 0x63, at the map's border or against a
  unit of its own side; river and water cells are open ground. A bridge is a look: it neither opens nor closes a way.

**What the toolkit makes of it** (its Stages tab and `fk_stage`, branch `tk-beach`; the toolkit's `STAGES.md`, "Beaches and bridges", has
the user's side). Both are derived from the painted cells (never painted into them) and go into everything the mod gets: the terrain file,
the ground's tiles, the overview, the minimap and the checks.
* *The beach:* field cells whose middle lies within the width (2.5 cells by default, plus 0.4, with a smooth noise of about 0.35 x the
  width) of the smooth shoreline of the "Coasts" field above, and every field cell beside the water, become wasteland; a cell beside a
  road, a mountain or any kind other than field, wasteland, forest, water or river stays field (the tiles of stage 3 have no road-sand
  edge, and the game never puts one there); cells erased by hand stay. On a test coast: 100% of the coastal cells, 91% two cells in, 50%
  at 2.5, 31% at three and none from 3.5, 2.6 cells deep walked inland (stage 3: 100, 87, 48, 25, 4%, 2.6). On a stage started from a
  game stage only cells within the width plus two of a changed water cell get sand.
* *The crossings:* a road painted across a river cuts the river's middle line ("Rivers" above) into two free ends; two ends up to 10 cells
  apart that point at each other (about opposite, within 2.5 half-widths to the side) with mostly road between them are a crossing, and
  the road cells within the half-width of the line between them become river cells (17 where the tile set gives 17 a square of its own,
  as stage 7's, else the river's own id). A wide river's cut ends thin into forks, so road cells with river on both sides along the
  river's own axis (its cells' main axis within 9 cells) are a crossing too. The river's direction at a crossing is its cells' main axis
  (the thinned line bends towards a cut's sharp corner).
* *The bridges:* `local:14:8` as a prop per crossing in the stage's own entry (group 19, placement 8, props 4032 on), its middle (the model
  box's, read from the disc: (581.65, 551.7) model units from the piece's origin, 90.2 x 50) on the crossing: where the road's line (the
  road cells joined to the crossing on the two banks) meets the river's; turned along the road; length = strip width / cos(a) + deck width x
  tan(a) + two cells of bank (a the road's angle from square across the river), at least the game's (scale 1), at most twice; at the
  higher bank's height. Checks warns past 30 degrees, past 1.5 times and when twice is too short.
* In the game (stage 27 of the proof, `<scratch>/review/files/tkbeach/`): the props load from the stage's entry as any props (group 19 in
  placement 8), both bridges stand where the tab shows them with the river running under them, and a team of Yugi's first mission walks
  over the angled bridge along the road (14 units from its middle at the nearest).

### Proof: stage 3 rebuilt from its terrain

`rebuild_check.py 3` (the tiles of stage 3 from stage 3's terrain, the parameters above, its tile table and UV table):

| Check | Result |
|---|---|
| square and rotation as on the disc | 7,256 of 7,372 cells (98.43%) |
| same square, another rotation | 72 (71 of them plain squares the modeller turned) |
| another square | 44 (0.6%: hand edits) |
| UVs on the matching cells | 29,024 corners, all equal to the disc's |
| heights | every grid vertex equal to the disc's |
| top-down picture (8 pixels a cell, nearest texel) | 98.51% of the pixels identical, mean difference 0.29 of 255 |
| not rebuilt | the 156 shore polygons (hand work) |

Stage 1 the same way: 99.23% of the cells, 99.29% of the pixels.

In the game (below, "Tests"): the same rebuild as a mod's piece (stage 26 = stage 3 by reference with the rebuilt ground, both textures
by reference) against the disc's own ground at the same frames: 90 to 97% of the pixels identical, mean difference 0.01 to 0.15 of
255, the rest one-step shading differences (the normals: the modeller's against central differences) and the 0.6% hand edits.

## Part 2: texture references

A mod's own scene archive may say that a texture slot takes its pixels from an image of the disc. The game fills them in when it reads
the archive, so no disc pixels are ever in a mod. Code: `src/port_texref.c` (`port_texref.h` has the format).

### The format (in the archive)

    public symbol "texture_refs" -> u32 count                          1 .. 64
                                    { u32 image;    pointer to the slot, an HSD_ImageDesc of this archive
                                      u32 source;   pointer to "local:<stage>:<piece>" or "battle:<arena>:<piece>"
                                      u32 index;    the image's number in that piece
                                      u32 reserved; 0 } [count]

* **The slot declares the image:** its `HSD_ImageDesc` has the expected width, height, format, mipmap flag and maxLOD, and its
  `image_ptr` points at an area of the archive of exactly `GXGetTexBufferSize(width, height, format, mipmap, maxLOD + 1)` bytes (zeros by
  convention) that holds no pointer. The image must match exactly; a mismatch is refused.
* **Image numbers:** every `HSD_ImageDesc` once, in draw-tree order: model set 0 first; in a joint its DObjs in list order, each DObj's
  material's TObjs in list order; then the joint's children depth first, then its next joint. Instance, particle and spline joints hold
  no DObj; images only a material animation names (texture swaps) are not numbered. Stage 3's ground (`local:3:5`): 0 the 1024 x 512
  atlas, 1 the 256 x 256 overview; its forest (`local:3:6`): 0 the canopy, 1 the second canopy texture, 2 the trunk strip.
* **Palettes are refused** (C4, C8, C14X2 on the slot or the source): their colours are a separate object (the TObj's TLUT
  description), which a reference does not carry. No retail ground, forest or water texture uses one.
* **Mipmaps are handled:** a mipmapped source (the water's I8 ripples) is copied whole, every level, into a slot that declares the same
  mipmap flag and maxLOD. A TObj's LOD description is the mod's own (copy the numbers of the source's).
* **Where it works:** every scene archive the game reads through its scene loader (stage pieces, arena pieces, a whole `LOCALnn.MRG` or
  `BATTLEnn.MRG` replacement's records; other model archives such as monster models go through the same loader, not tested) is filled in `model_host.c` just before the converter reads it; a prop's own file
  (`props.md`) is filled when its group's combined model is built (`port_props.c`). Every such file is checked when the mod is scanned
  (`port_mods_check_hsd`, `port_props_check_asset`).

**Why in the archive, not beside it in the entry:** the archive then carries its own declaration and works unchanged wherever a file
of the mod can go (a stage piece, an arena piece, a record of a scene archive, a prop), with one check in the one place every model
archive is checked; an entry beside it would need a key per use (scenery, props, records) and slot numbers that only make sense with the
archive in hand. **Why the slot is reserved in the file:** the record's size, the scene archive's layout and the scene buffer's budget
stay what the file says, so the layout code needs no disc read, a partial read of a record still works, and the fill is a plain copy
over bytes that hold nothing else. The zeros cost file size (256 KB for an atlas) but compress to nothing in a zip.

### The checks (Mods tab and log)

| Check | When | Line (examples from the live run, `mods_tab_checks.png`) |
|---|---|---|
| a slot of another size or format | scan: the file is refused | `new_stage.27.scenery.5: refused stage/wrong_size.dat: texture reference 0: the slot declares 512 x 512 CMPR, but image 0 of local:3:5 is 1024 x 512 CMPR` |
| an empty piece, a piece the disc does not have, a source that is no scenery piece | scan | `texture reference 0: "local:3:18": piece 18 of Model/LOCAL03.MRG is empty on the disc` |
| an image the source lacks | scan | `texture reference 0: local:3:5: it has 2 image(s), numbered 0 to 1; there is no image 5` |
| a palette slot or source | scan | `... the slot is in the palette format C8; palette formats are refused (their colours are a separate object, ...)` |
| a pixel area with pointers, overlapping the table, two references on the same pixels, a damaged table | scan | `... the slot's pixel area (0x..., 32 bytes) holds pointers or other objects of the archive; it must be an area of its own (zeros)` |
| each filled texture | load (log) | `[texref] scene archive of 820400 bytes: texture 0 filled from image 0 of local:3:5 (1024 x 512 CMPR, 262144 bytes)` |
| a fill that fails at load (the disc changed since the scan) | load (log) | `[texref] scene archive of ... bytes: ... (the slots keep the archive's own pixels)` |

## Part 3: a new stage started from a retail stage

    [new_stage.28]
    vanilla = 3                                          # retail stage 0 to 22 (23-26 have no map)
    base.2.x = 150.0                                     # the mod's changes on top, as for any new stage
    base.2.z = 120.0
    base.2.y = 20.94                                     # a moved base needs the terrain's height at its new place
    base.2.name = "Moved Keep"
    terrain.cells = [[30, 50, 30, 89, 99], [40, 41, 0]]  # [row, column, id] or [row0, column0, row1, column1, id]: cells 0..89
    terrain.heights = [[45, 45, 30.0]]                   # the same for grid points 0..90, heights in world units

| Part | By reference to the retail stage | The mod overrides with |
|---|---|---|
| `StageDef` (placements, flags, lights, fog) | yes (as `donor`) | `place.*`, `env.*` |
| base geometry (row of `map_stage_nodes`) | yes | `base.<n>.x/y/z/radius/type/heading` |
| base names and descriptions | yes (the new stage's messages show the retail ones) | `base.<n>.name`, `base.<n>.desc` |
| scenery pieces 0-19 | every piece the mod does not give, as `local:<stage>:<piece>` | `scenery.<n>` (a file or another reference) |
| terrain (`mapNNN_map_NNN.dat`) | yes, served from memory | the patch (`terrain.cells`, `terrain.heights`); or a whole file of its own (the patch then goes on that) |
| world file (`MAPnnnW.DAT`) | yes | a file of its own |
| minimap (record of `Texture/MINIMAP.MRG`) | yes, a `disc:` record of the retail stage's minimap | `files/Texture/MINIMAP.MRG/0NN.tpl`; a patch of cells without one gets a warning (the minimap does not show the changes) |
| missions, saves | as any new stage (`new-missions.md`): a mission names the stage with `[mission.<s>.<n>] stage = 28` | |

Not by reference: the terrain patch is applied once when the set of mods is resolved (the patched file is in memory, 41 KB); the retail
stage's own entries stay untouched, so the retail stage and the new one can be played side by side. The patch is applied in list order,
cells then heights; a cell id must be one a battle can use (as in a terrain file); a later mod's list replaces an earlier mod's list for
the same stage (one key each). Code: `port_stages.c` (snapshot of the retail terrain and world files, the patch, the base texts),
`port_mods_data.c` (`port_dataset_plan_stages`: the pieces by reference), `port_mods.c` (`add_vanilla_files`), `port_data_tables.c`
(`resolve_terrain_patch`).

### The checks (Mods tab and log)

| Check | When | Line |
|---|---|---|
| `vanilla` naming a stage without a map (23-26) or out of range | scan: the entry is refused | `new_stage.28.vanilla needs a retail stage with a map, 0 to 22 (...)` |
| a patch entry outside the grid, reversed corners, a short entry, a height out of range, an unknown member | scan | `new_stage.26.terrain.cells entry 1: rows and columns are whole numbers 0 to 89 (the 90 x 90 cells)` |
| a cell id no battle can use (as `port_arena_terrain_id_ok` judges) | scan | `new_stage.28.terrain.cells entry 2: id 19: ...` |
| changed cells with the retail minimap | resolve: a warning on the mod | `new_stage.25: the minimap is stage 3's and does not show the 1 changed cell rectangle(s); give the stage its own (files/Texture/MINIMAP.MRG/025.tpl)` |
| a patch with no terrain to go on (no `vanilla`, no terrain file) | resolve: a refusal line on the mod | `new_stage.27: the terrain patch has no terrain to go on (...); it is not applied` |
| the stage defined | install (log) | `[mods] new stage 28 ("Vanilla28"): starts as retail stage 3 by reference (its terrain with the mod's patch, world file, scenery, bases and base texts), 14 scenery piece(s), ...` and `[mods] new_stage.28 ("Vanilla28"): terrain patch: 2 cell rectangle(s) and 0 height rectangle(s), 46 cells and grid points written` |

## Tests

| Check | Result | Screenshots (`<scratch>/review/files/vground/`, the port's own captures) |
|---|---|---|
| `--selftest` | **2,181 PASS, 0 FAIL**; `port_selftest_vground.c` adds 30: stage 3's ground numbered (2 images, their sizes), a slot filled byte for byte from the disc's atlas, the model archive check passing it; refusals of another size, another format, an empty piece, a stage that does not exist, a source that is no scenery piece, an image the source lacks, a palette slot, a pixel area holding a pointer; an archive without references; the entries of `vanilla` and the patch and their refusals (a stage without a map, a cell outside the grid, an unusable id, reversed corners, a short entry, a height out of range, an unknown member); a stage 27 piece with a reference loaded through the game's scene loader with the disc's atlas in its slot; the mismatched mod's Mods-tab line; stage 28 = stage 3 (every piece by reference, its placements with stage 28's model ids, its bases with two moved, the terrain with only the patch changed, its world file, its minimap as record 28, base 1's name and description stage 3's, the mod's base name); a mod without these features adds no terrain, world file or minimap | |
| **stage 27**, generated by the recipe from a painted terrain (fields, a road, a river, three forests, hills, two mountain massifs, a brown field) with stage 3's tiles by reference, its own overview made from the terrain, a forest piece and two river layers with references to stage 3's piece 6 and stage 7's pieces 2 and 4 (and their animation), stage 3's sky, base models and pointer by reference; Yugi's first mission (`[mission.0.0] stage = 27`, start hour 9, 17, 21) | the map loads and plays; 8 texture fills logged; 37 of 8,100 cells on a fallback square | `s27day_*.png`, `s27eve_*.png`, `s27night_*.png` (`map`, `zoom0`, `pan1`-`pan4`) |
| retail stage 3 with the same mission and the same views, day and night | the reference look | `s3day_*.png`, `s3night_*.png` |
| **stage 28 = stage 3 by reference**, nothing changed, the same mission and views | **pixel for pixel identical** to stage 3 in all 6 views | `s28plain_*.png` |
| stage 28 with two bases moved and a wall row of changed cells (and a forest patch): a team ordered from base 1 south across the wall | it stops at z = -480.0, the wall's edge, and stays (300 frames x 12); on the unchanged stage 28 the same order walks on to (608, -24.5); the moved bases stand at their new places on the ground; the minimap warning in the log | `s28wall_map.png`, `s28wall_wall_stop.png`, `s28bases_pan1.png`, `s28bases_pan2.png` |
| **stage 3's ground rebuilt by the recipe** (stage 26 = stage 3 by reference, scenery.5 the rebuilt ground, atlas and overview by reference) against the disc's ground | 90-97% of the pixels identical, mean difference 0.01-0.15 of 255 | `s26rebuilt_*.png` |
| **the river, follow-up**: close-ups of retail stage 7's river and stage 27's from the same height and angle, by day and at night (stage 27 with stage 7's lights, `donor = 7`), and two frames one second apart | the same grey-brown sparkling water with soft banks; the middle (98, 95, 82) against (99, 97, 82); in one second 62% (stage 27) and 71% (stage 7) of a river crop's pixels change; the trace shows both stages' pieces 2 and 4 playing 480 and 14,400 frames at 30 a second (`[scene] slot 0x16 (placement 2) model 7702: animation set 0 at frame 327.0 of 480`, stage 7 the same with model 5702) | `river_closeup_day_retail7_vs_s27.png`, `river_closeup_night_retail7_vs_s27.png`, `river_motion_1s_pairs.png` (top stage 7, bottom stage 27), `s7river_pan0*.png`, `s7river_night_pan0*.png`, `s27river_lights7_pan0*.png`, `s27river_lights7_night_pan0*.png`, `s27day_river_pan0*.png` (stage 3's lights), `s0sea_pan0*.png` (the retail sea and surf); the whole stage again with the final river and minimap: `s27day_final_*.png`, `s27night_final_*.png` |
| a mod without these features (retail stage 3 with a mission redirect) on the merged build before the lane and on this build | pixel for pixel identical in all 6 views | `s3day_mainbuild_*.png` |
| the Mods tab with a mod of refusals (a wrong size, an empty piece, an image the source lacks, `vanilla = 25`, a cell outside the grid) and a patch without a minimap | "5 refused" and each line; the warning | `mods_tab_checks.png` |

Runs windowed on monitor 2, muted, unpaced, with a scratch card, cache and settings, build `<scratch>/review`. Drivers and the generator:
`<scratch>/work/vground/tools/` (`make_vground_mods.py`, `make_runs.py`, `vgplay.py`, `shotcmp.py`, `make_checks_mod.py`, `modstab.py`; the
mods are scratch, with references only). Not run: Dolphin (all of this is PC-only); a texture reference in a prop's own file live (the
self test covers the fill path of stage pieces; props' fill is the same function, not run live); an arena piece with references live;
`battle:` sources live; the decomp build (no decomp source changed).

## What the toolkit would need

(Not in this lane; the toolkit is its own repository.)

* **The generator rules** (Part 1): per cell the corner materials by majority of the grid point's cells, ties by the source stage's
  priority (the table above), forest cells as the forest square, water not counted (or as the beach where the source stage does that);
  then the source stage's tile table (pattern -> square and rotation), falling back to any atlas square whose corners fit, then to the
  plain square. Read the tile table, the corner classes and the UV values from the user's disc for the chosen source stage (as
  `fit.py`, `tilemap.py`, `imgcorners.py`, `vgen.py uv_table` do); ship no disc numbers beyond the rules. Warn on patterns the source never
  shows (a chessboard of two materials, three materials at a cell, a pair with no transition squares: road against mountain on stage 3)
  and offer to fix them (widen a region by a cell).
* **The ground archive:** one joint (`ROOT_OPA | OPA | LIGHTING`), one DObj, rendermode 0x2035, ambient 0x808080, diffuse 0xB3B3B3; TEX0 a
  1024 x 512 CMPR slot referencing `local:<source>:5` image 0, flags 0x30010, blending 1.0, clamp; TEX1 the overview, 256 x 256 CMPR, flags
  0x30010, blending 0.5, scale (1, -1, 1), translation (0, 1, 0); a 91 x 91 position grid (y = h / 2), per-vertex normals, TEX1 UV per grid
  point ((x + 720) / 1440, (720 - z) / 1440), TEX0 UV per square corner; one quad per cell (SE, SW, NW, NE), all `GX_INDEX16`.
* **The overview** (the modder's own picture): the tiles' colours softly blended between corner materials, a grain, blurred about 2
  pixels, forests darkened to about 0.45, water as the beach (or the river bed), a dark spot under each base; 256 x 256 CMPR, row = z.
  A paint-over layer in the editor is the natural next step.
* **Forests:** the canopy as the 0.5 contour of the forest share of each grid point blurred over a cell (marching squares), 8 model units
  over the ground inside, 2 at the outline, the source's piece 6 textures by reference (images 0, 1: repeats 30 and 4, blending 1.0 and
  0.5), a skirt of 2-unit quads with image 2 along the outline.
* **Water:** the layers of "Water" above, built as the retail ones: strips along a smooth centre line for a river (piece 2: 5
  columns, piece 4: 2 columns), flat meshes over the water's area for a sea (pieces 1 and 3) and a band along the coast for the surf
  (piece 0); the source's textures by reference (all three, the bank masks included), its TObj, material and PE numbers, its UV
  rules, and its material animation decoded from the user's disc and written as float key streams (the layout above); terrain heights
  -8 in a river's bed rising over 2 to 3 cells; the overview paints a river's bed grey-brown and the minimap a grey-brown band (never
  blue: the retail rivers are grey-brown); the stage's lights decide the brightness, so a river next to stage 7's look takes stage
  7's lights (`donor`).
* **The vanilla-start workflow:** pick a retail stage (0-22), see its terrain, bases and pieces; paint changes as a patch (store only the
  changed rectangles, `terrain.cells` / `terrain.heights`), move bases with their `y` taken from the terrain, rename bases, swap pieces;
  warn when cells change and the minimap is still the retail one (offer to generate one); write `[new_stage.<id>] vanilla = <stage>`.
* **Image numbers** for references: list a piece's images in the order above with size, format and mipmaps, so a slot can be declared
  to match; refuse palette images.

## Limits

* The generated ground matches the retail look rule for rule, but not the modeller's hand work: plain squares turned by hand (1% on
  stage 3, a pattern on 14, 18 and 22), hand-edited cells (0.6%), and the retail forest and water meshes' exact outlines (the toolkit
  follows their measured rules: shorelines within about a tenth of a cell of retail's, canopy outlines within 0.1 to 0.2 cells; its forks'
  fans and the surf's sharp-turn triangles are its own).
* The scratch generator of this lane makes no sea (the layers and their animation are documented above; the toolkit makes the sea, the
  surf and the shore).
* Texture references take scenery pieces (`local:`, `battle:`) as sources; monsters, cut-scene models and TPL textures are not offered.
* Palette textures cannot be referenced.
* `vanilla` takes stages 0-22; a vanilla stage's pieces can be replaced but not removed (give a piece of the mod's own to change one).
