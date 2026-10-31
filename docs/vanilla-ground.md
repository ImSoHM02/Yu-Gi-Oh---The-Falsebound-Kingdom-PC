# Vanilla grounds: the retail recipe, texture references and stages started from a retail one (2026-11-01, lane VGROUND)

State: the ground of every retail map stage is now understood well enough to generate a new one that looks like the game's own (the
recipe below, checked against the disc). On the PC a mod's own scene archive can take a texture slot's pixels **from the disc**
(texture references), so a generated ground can wear a retail stage's tile atlas without a single disc pixel in the mod. And a new stage
(23-28) can **start as a retail stage** by reference (`vanilla = <stage>`): its terrain, world file, minimap, scenery and base texts,
with the mod's changes on top.

Game facts (what the pieces are, the mesh, the material, the tile rule) are in the handbook, `docs/game-engine.md` 4.6, "How a stage's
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

### Water

The sea layers are flat meshes over the water cells only (their outline follows the coast), at y = -0.1 (piece 1: two I8 128 x 128
textures, repeats 21 and 20, translucent material, diffuse 0x4C6666) and y = -0.2 (piece 3: CMPR 128 x 128 repeats 21 and 20 plus a
64 x 64 I8 at the vertices' third UV set); both scroll their textures through material animations of 14,400 frames. The surf (piece 0)
at y = 0.05 over the shore cells, 480 frames. A river (pieces 2 and 4) is the same at y = -1, repeats 2 to 5. The ground under water is
absent on the sea stages (the background shows through the translucent layers only where no ground is), grass under a river. A
generator can make flat layers over its water cells with the source stage's textures by reference; the scrolling needs a material
animation of its own (not written in this lane: the generated water of stage 27 is still).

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
