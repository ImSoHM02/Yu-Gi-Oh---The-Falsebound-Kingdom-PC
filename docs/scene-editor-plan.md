# 3D scene editor and props (plan, 2026-11-01)

The owner's request (2026-11-01): make the toolkit's New arenas and Stages tabs much better, with assets loaded from the disc and
placed by hand in a proper 3D space. This file is the plan the lanes work from; each lane's own doc records what was built.

## Owner rulings (2026-11-01)

| Question | Ruling |
|---|---|
| Which tab first | The New arenas tab; the Stages tab after it |
| Disc assets offered for placing | Whole pieces (arena and stage scenery, base buildings, cut-scene models, monsters) and any single mesh (DObj) of a piece. Cutting objects out of a whole-map mesh with a box is research, not promised |
| Stage ground | Textured with the game's own textures, by reference: the game puts the disc's pictures in at load, nothing from the disc goes into a mod |
| The 0x1D0000-byte scenery buffer | Raised on PC as high as is safe |
| Props on the game's own arenas and stages | Yes, the same format as on new ones |
| Static props from the modder's own glTF files | Yes, in a later phase |
| A "Test in game…" button in the toolkit | Yes, with neutral wording: it names only "the game program" the user points it at (an exception to the toolkit-stands-alone rule) |

## What the disc and the game give

**The disc's scenery is coarse** (`fk_toolkit --info`, 2026-11-01):

- Stage 0's ground pieces are single meshes over the whole map: pieces 1 and 3 are 1 joint and 1 DObj each, bounds -720 to 720 in model
  units (the whole map at the map's scale 2).
- Arena pieces are whole rooms or landscapes: arena 0 piece 2 is 3 DObjs over about 4,000 x 4,400 units; arena 6 piece 2 (the castle)
  is 15 joints and 25 DObjs in one piece.
- Stand-alone objects: the base buildings (pieces 10 to 17 of every stage, one model per node type, 10 types, about 37 to 50 KB each, for
  example stage 0 piece 10: 6 joints, 16 DObjs, bounds about 90 x 44 x 60), a few arena pieces (arena 6's window glows and torches,
  pieces 0 and 1), the 24 cut-scene models of `Model/SCENE.MRG`, and the monsters.

**What the engine allows** (handbook 2.3 and 4.6):

- 40 model slots: 0 to 19 for characters, 20 to 39 for scenery. A place has 20 `ModelPlacement`s (0x1C bytes: model id, `s16` position,
  `s16` turn in degrees, two flag bytes, a joint mask per time of day); placement i goes into slot `0x14 + i`. There is no scale: the map
  draws every piece at scale 2 (the sky at 2, 3, 2; `map.c`'s `model_set_scale` calls), the battle sets none.
- On a map the placements have fixed jobs: 0 the ground, 1 to 8 free scenery, 9 the sky, 10 to 17 the base models (moved to the bases),
  18 nothing, 19 the pointer. In a battle all 20 are scenery; 0x14 and 0x15 take the God-summon tint in arenas 14, 17 and 18 (and in a
  new arena that is `like` one of them).
- Flags per time of day: shown, shown one battle in ten, fog, shadow pass (battle); the map reads only the day bits.
- Model ids: `100 * arena + piece` and `5000 + 100 * stage + piece`; `model_load_scene` reloads a slot only when its id changes.
- All pieces of a place share one buffer of 0x1D0000 bytes (`arena + 0xB68000`, below the heap), read whole and cut by the offset
  tables (`port_mods_layouts.c`); the card menu reads `Texture/PICTURE.MRG` into the same region.
- Draw order: the scenery slots last placement first, each piece whole (opaque pass, then translucent), then the monsters far to near.
  Several pieces rely on that order (arena 6's torch glows, arena 7's light pools).

**What the toolkit already has:** the Scene tab places any catalogue model with position, turn and scale, draws an arena or a stage
with its lights and fog in the battle's order, captures pictures, and has drag rings for joints. The New arenas tab has no 3D view (lists
and numbers). The Stages tab paints a 2D map and has a 3D preview to look at only.

So placement has two tiers: moving the 20 placements in 3D needs no game change; placing any number of objects with scale needs the
game feature below (**props**).

## The parts

1. **A shared 3D editor (toolkit).** One component that both tabs use, built on the Scene tab's renderer:
   - a viewport with orbit and fly cameras (right mouse and WASD), the place's lights and fog, a time-of-day switch;
   - an asset browser with thumbnails (rendered once and cached in the user folder): arena pieces, stage pieces, base buildings,
     cut-scene models, monsters, the mod's own files, and the single meshes of a piece;
   - click to select, handles to move, turn and scale, snapping (grid, the ground, angle steps), several selected at once, duplicate,
     an outliner list, undo and redo;
   - a live meter of the scenery memory against the budget.
2. **The New arenas tab in 3D (toolkit only).** The 20 placements moved and turned in the view (written as the `place.<n>` members, as
   today; whole units and degrees, no scale). Overlays: where the monsters stand, the battle camera's positions and a "look through the
   battle camera" view, the eight lights as markers (drag, recolour, type), the fog live, per time of day.
3. **Props (game first, then toolkit).** A mod lists props per place; the game builds them at load into combined models (below).
4. **The Stages tab in 3D.** The terrain shown and edited in 3D (the same brushes on the surface), the bases with their buildings, props
   snapped to the ground, a "blocks units" option per prop that writes its footprint into the terrain as wall cells (on by default for
   buildings), a preview from the game's own map camera, and a scatter brush (trees or rocks with random turns and sizes).
5. **Later:** textured ground by reference; static props from glTF files; the "Test in game…" button.

## Props: the game side

A starting point for the format; the lane fixes it and documents why it changed anything:

    [props.arena.20]                     # also props.arena.0-18 (retail), props.stage.27, props.stage.0-22
    group.0.place = 5                    # the placement the group's combined model fills (default: the first free one)
    group.0.show = [true, true, false]   # day, evening, night
    group.0.fog = true
    group.0.shadow = false
    prop.0.asset = "battle:6:2"          # battle:<a>:<p>, local:<s>:<p>, scene:<n>, monster:<id>, or a file of the mod
    prop.0.part = 12                     # optional: one mesh (DObj) of the piece
    prop.0.pos = [120.0, 0.0, -340.0]
    prop.0.rot = [0, 45, 0]              # degrees
    prop.0.scale = [1, 1, 1]
    prop.0.group = 0

**The mechanism to prove first:** a combined model built in host memory for each group: one root joint, a child joint per prop that
carries the prop's transform, and under it the prop's joint tree built from the asset loaded once and shared by all its copies (HSD builds
runtime joints from descriptors, so 50 trees should cost one tree's model data plus 50 small joint trees). It must keep:

- the assets' own animations and material animations (water, texture scrolls), built alongside the joint trees;
- a single mesh of a piece (a DObj chain that holds only that DObj, sharing the materials and geometry);
- the PObj masks (the first 32 PObjs of a slot), the bounds, and the opaque-then-translucent passes (inside one combined model every
  prop's opaque parts draw before any translucent part, which suits glows);
- the model ids' rule (a combined model gets an id of its own, so `model_load_scene` reloads it when the list changes).

Things to settle: what happens to the descriptors' `next` links when one asset sits under several parents, whether `monster:<id>` can
stand in one pose cheaply (otherwise drop it and say so), and how a prop group takes a placement on a retail place (free placements only,
unless the mod says it replaces one; list the free placements of every retail arena and stage).

**Fallback** if the combined model does not hold: more scenery slots under `TARGET_PC` (more invasive: the battle and map code walk slots
20 to 39 and the 20 placements directly).

**The budget:** find how far the PC can raise the 0x1D0000 bytes (a larger region, or a host buffer of its own for scenery in battles and
on the map, leaving the card menu's use alone), set the limit, and leave out what passes it with a line in the Mods tab.

**Checks** (Mods tab): an unknown asset or part, a group without a free placement, the limits (props per place, groups per place: the
lane's call), the budget.

**Units and walls:** props are scenery only; units are stopped by wall cells. The toolkit writes a prop's footprint as wall cells into
the terrain; the game needs no change for that.

## Lanes

| Lane | Repo | What | When |
|---|---|---|---|
| PROPS | main (port) | the game side of props, the budget, retail places | now |
| TK3D | toolkit (+ the modding guide) | the shared 3D editor, the New arenas tab in 3D | now |
| TKPROPS | toolkit | props in both tabs, the Stages tab in 3D | after PROPS and TK3D merge |
| later | both | textured ground by reference (the game puts the disc's textures into a ground's materials at load; terrain kinds blended at the borders), static glTF props, Test in game… | after TKPROPS |

The toolkit's route editor (after ENEMYROUTES) works in the Scripts tab's Map view and the Stages tab's map; TK3D adds new files and the
New arenas tab, so the two do not meet until TKPROPS.

## Risks

- The combined model depends on how HSD builds joint trees from shared descriptors; if that fails, the fallback above.
- Big props from several places fill the budget fast: one stage ground is 100 to 600 KB.
- Cutting one object out of a whole-map mesh needs triangle surgery at load; research only.
- Picking in the view: bounds first, triangles where the meshes allow it.
