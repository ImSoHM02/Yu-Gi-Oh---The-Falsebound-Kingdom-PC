# Modding guide

How to mod Yu-Gi-Oh! The Falsebound Kingdom on PC: what a mod can change, how to make each kind by hand and with the Falsebound Kingdom
Toolkit, and what the game refuses. You need the game, your own disc image and the toolkit
([Yu-Gi-Oh---The-Falsebound-Kingdom-Toolkit](https://github.com/ImSoHM02/Yu-Gi-Oh---The-Falsebound-Kingdom-Toolkit)); no source code.

A mod is a folder of files. It never changes your disc image, and nothing in it is ever run: models, pictures, scripts and tables are
data the game reads instead of the disc's. The game checks what it can before it uses a mod and refuses the rest with a message, but a
crafted file can still crash it: install only mods you trust.

Contents: [Getting started](#getting-started) · [Replacing files](#replacing-files) · [Models, pictures and other records](#models-pictures-and-other-records)
· [Stats and tables](#stats-and-tables) · [Text](#text) · [Cut-scenes](#cut-scenes) · [Mission scripts](#mission-scripts) ·
[New missions](#new-missions) · [New map stages](#new-map-stages) · [Arenas](#arenas) · [New monsters](#new-monsters) ·
[Attack effects and effect skins](#attack-effects-and-effect-skins) · [Movies](#movies) · [Limits](#limits) ·
[Full references](#full-references)

## Getting started

**The mods folder.** `mods/` next to `yugioh_fk.exe` (or in the folder given by `--data-dir`; when the game's folder cannot be written, the
per-user folder; the Help tab of the settings menu names the folder in use, and `yugioh_fk --print-paths` prints it). Press **F1** for the settings menu; its **Mods** tab has **Open mods folder**.

**A mod is one folder** inside it. The folder's name is the mod's name; a name that starts with `.` or `_` is skipped (a place for work
in progress). Inside:

    mods/
      MyMod/
        mod.ini        optional: name = ..., author = ..., version = ..., description = ..., requires = ...  (# starts a comment)
        files/         files and records that replace the disc's, at their disc paths
        data/          table, text and other edits (*.toml files, read in alphabetical order) and data/events.bin
        ...            any other folders the data files name (missions/, monsters/, skins/, a stage's pieces)

`data/*.toml` files are TOML: `[section]` headers and `key = value` lines, numbers in decimal or `0x..`, strings in quotes, `#`
comments.

**Mods that build on other mods.** `requires = ArenaPack, OtherMod` in `mod.ini` names the mods yours needs, by folder name (or by
their `mod.ini` name when no folder has that name). A mod it requires always loads before it. Today the line lets your mod use the new
arenas of the mods it names ([Arenas](#arenas)); a mod it names that is not installed or is switched off is listed on your mod in the
Mods tab, with the entries that needed it.

**Load order.** Several mods can be installed. The Mods tab lists them in load order with a checkbox each and arrows to move them;
where two mods change the same file, record or value, **the lower one in the list wins**, and every such conflict is listed. A newly
installed mod loads last. The order and the checkboxes are saved at once.

**Seeing what the game made of a mod.** The Mods tab shows, per mod, how many files, records and data edits it brought, and its
messages: every refused file or entry with its file, line and reason ("`data/monsters.toml line 4: monster.12.base_hp = 70000 is out of
range`"). A refused entry is left out; the mod's other entries still load. The same lines go to the game's log.

**Applying changes.** **Apply now** in the Mods tab installs a changed list at once, but what the game already built stays (a roster
made at New Game, a model already loaded, an open menu). Restart the game to apply everything.

**Start from the game's own values.** `yugioh_fk --dump-data <folder> --disc <your image>` writes every table, every message and the
cut-scenes in the mods' own format. Copy the sections you want into your mod and change them. The dump holds the game's content: keep
it for yourself, never share it.

**Sharing.** Share only what you made: your mod's data files and your own models and pictures. A mod folder the toolkit writes holds
whole game files when you replaced whole files (an edited mission script is the game's script); for those, share the toolkit's `.fkp`
patch instead, where the toolkit can make one.

**With the toolkit.** Every tab ends in the Patch tab's list; **Mod folder…** writes the list as a mod folder (the toolkit's README,
"Making a mod"). To change a mod later, open its parts back in their tabs and write into the same folder again.

**Trying a stage or an arena at once.** The toolkit's **Test in game…** (New arenas and Stages tabs) writes the mod into a test folder
of the toolkit's own and starts `yugioh_fk.exe` (chosen once) with only that mod, in a save folder of its own, straight in the place: a
new stage on its map through its "Try it with" mission (no briefing, no Team Make Up), an arena in a battle at the time of day the
editor shows. The same starts work by hand: `yugioh_fk --mods-dir <folder> --start-mission y01,map=1` and
`yugioh_fk --mods-dir <folder> --start-battle 20,time=night` (`mission-select.md`, "Straight to a map or a battle"); a value the game
cannot start (an arena no installed mod defines, arena 19 unrepaired) ends the run with the reason.

## Replacing files

Any file on the disc can be replaced by a file at the same path under `files/` (case and slash direction do not matter):

    MyMod/files/y01.lsc                 Yugi's first mission script
    MyMod/files/icon/card_y.bin         a memory card icon

`files/<path>` replaces the whole file, and its size may differ, except where the game reads a file into a buffer of a fixed size.

**With the toolkit:** Patch tab, select the file, **Replace file…**, then **Mod folder…**.

**Refused:** a file the game's buffer cannot take: a mission script must be exactly 16,688 bytes, a map terrain
(`map000_map_000.dat`...) 41,248, a `MAP000W.DAT` 1,236; `Texture/PICTURE.MRG` and the `Model/BATTLE*.MRG` / `LOCAL*.MRG` archives at
most 1,900,544 bytes, `sd_intr/SECTL.MRG` 65,536, a memory card icon file 16,384. `effect/B_MODULE.MRG` and `Z_MODULE.MRG` are always
refused: they are program code, and mods are data only.

## Models, pictures and other records

The big archives hold many records (one model, one picture, one sound cue slot each). A **folder** named like the archive replaces single
records, named `<index>.<extension>`:

    MyMod/files/Model/MONSTER.MRG/042.dat       the model of monster 42
    MyMod/files/Texture/PICTURE.MRG/042.tpl     the card picture of monster 42 (a 96 x 96 texture)
    MyMod/files/Model/BATTLE03.MRG/005.dat      scenery piece 5 of arena 3
    MyMod/files/sd_intr/SECTL.MRG/042.bin       the sound cues of monster 42

The rest of the archive stays the disc's. For monsters and pictures the index is the monster's number (the Text & Data tab's monster
list shows it).

**With the toolkit:** a monster model from a glTF (Blender) onto a monster's skeleton: the Import tab (its guide `IMPORT.md`), **Add to
patch**. A card picture: Patch tab, `Texture/PICTURE.MRG`, **Replace record…**, and choose a PNG (any size: it is scaled to 96 x 96 and
converted) or a TPL. Any other fixed-size record: **Replace record…** with the file.

**Refused:** a record larger than its room (a monster model 524,288 bytes including its size word, a picture 4,672); a model whose
header, tables or skeleton cannot be read, a texture that is not a TPL or whose images do not fit. Not checked: that a model has the
animations and joints the battle expects of that monster (use the monster's own skeleton: the Import tab keeps it).

## Stats and tables

The game's tables (monsters, items, marshals, growth and experience, affinities, arenas and stages, missions with their enemy
armies, start units, the card menu's duels) take edits by section and member:

    # data/monsters.toml
    [monster.0]
    base_hp = 4321
    base_atk = 3210
    name = "Mystic Whale"
    ability.0.name = "Sea Lord"

    [exp]
    level.5 = 200

A member left out keeps the disc's value. The names are the ones `--dump-data` writes and the toolkit shows in each column's tooltip.

**With the toolkit:** Text & Data tab: edit the cells, **Add to patch**, **Mod folder…** (written as `data/toolkit_edits.toml`).
**Export edits…** writes the same file to share.

**Refused:** an unknown table, element or member (the message lists the real names), a value of the wrong type or outside its range, a
Special module that names no effect, a monster or stage number past the table (use [new monsters](#new-monsters) and
[new map stages](#new-map-stages)). **Saves:** a save keeps levelled stats; changed base values count for monsters a save does not
have yet, a changed experience table changes every level at once.

## Text

    # data/text.toml
    [text]
    183 = "Mystic Whale"
    5 = "Line one\nline two"

Message numbers are the ones `--dump-data` lists (4 to 4790). A text is printable ASCII with `\n` for a line break, at most 250
characters. `[text.wide]` takes the same lines in the full-width letters the headings use. A message can also be an array of glyph codes
(`10 = [8193, 8194]`) for characters ASCII does not have. Your own new lines (for a new mission) use the numbers 0x4000 to 0x7FFF; every
mod starts at 0x4000 and the game keeps each mod's lines apart.

**With the toolkit:** Text & Data tab, **Messages**. **Refused:** a character outside the font, a text that is too long, messages 0 to
3 (the font's control entries). The game cuts a text to the room its window has.

## Cut-scenes

`data/events.bin` replaces the block of the 51 story cut-scenes (dialogue windows, portraits, fades, models, sounds). With the toolkit's
"More cut-scene numbers" the block can hold up to 255 cut-scenes with ids of their own, which mission scripts start.

**With the toolkit:** the Cut-scenes tab (its guide `EVENTS.md`), **Add to patch**, **Mod folder…**. **Refused:** a block the player
cannot run safely: unknown commands, a jump into the middle of a command, a script that never ends, and any jump or call that goes
backwards (in a mod every cut-scene must end; write a loop out).

## Mission scripts

A mission script (`y01.lsc` to `y23.lsc`, `s01.lsc` to `s22.lsc`, `j01.lsc` to `j11.lsc`) holds a mission's map set-up, its units,
dialogue, shops and win and loss conditions. Replace one as a whole file: `files/y05.lsc`, exactly 16,688 bytes, in the disc's format.

**With the toolkit:** the Scripts tab edits a script as text, checked the way the game reads it (its guide `SCRIPTS.md`).
**Refused:** a file of another size; an engagement command that names an arena no battle can use (see [Arenas](#arenas)).

## New missions

A story can get up to 16 missions after its last one (Yugi's 22, Kaiba's 21, Joey's 10); its ending moves after them.

    MyMission/
      data/mission.toml
      data/text.toml
      missions/tower.lsc        a mission script, exactly 16,688 bytes

    # data/mission.toml
    [mission.yugi.22]                  # the story (yugi, seto, joey) and the 0-based mission: Yugi's first new one is 22
    script = "missions/tower.lsc"
    key = "MyMission-tower"            # what a save remembers the mission by
    title = "The Lone Tower"
    stage = 0                          # a map: 0 to 22 of the disc, or a new stage
    enemy.0.marshal = 20
    enemy.0.monster.0.id = 27
    enemy.0.monster.0.level = 55

    # data/text.toml
    [text]
    0x4000 = "Take the lone tower."

**With the toolkit:** Scripts tab, **New mission…** writes a blank, working mission (a base each, eight units each, the four usual
conditions) for a story; the Mission view edits its table entry, enemy army (new monsters with a fixed id included), own lines, key
(pre-filled from the mod's name and the mission, `MyMod-y23`) and hub icons; the Map view places units on the mission's stage, also a
new stage of the Stages tab or of the mod folder the mission came from, and sets each base's owner, attitude and gold. The script list
then shows the new mission next to the story's ending under the same number (Yugi's ending `Y23.lsc` and a new `y23.lsc`), and the
ending's row says it now comes after the new missions. Write it with **Mod folder…** only.
**Refused:** a script of the wrong size, one that names an unusable arena, a mission after a gap (a 24 without a 23), more than 16 a
story. **Saves:** a save made in a new mission that is later removed or replaced continues at the last mission before it that still
matches, with a message; a finished story continues into new missions installed later.

## New map stages

A mod can paint new maps: stages 27 and 28 are free, 23 to 26 replace the disc's unused stages.

    MyStage/
      data/stage.toml                     [new_stage.27] donor, scenery.<n> = "<file>", base.<n>.x/.z/.y/.type/.name ...
      files/map027_map_027.dat            the terrain: 90 x 90 cells (kind and arena) and the heights, exactly 41,248 bytes
      files/Texture/MINIMAP.MRG/027.tpl   the minimap
      stage/ground.dat ...                the scenery pieces

A mission plays on it with `stage = 27` in its `[mission.<story>.<n>]`.

**With the toolkit:** the Stages tab paints terrain and heights, places the eight bases with their names, makes the scenery and the
minimap, checks the stage live and writes all of it (its guide `STAGES.md`). The stage looks like the game's own maps: its ground is made
from a retail stage's tiles (pick the stage under **Tiles**) by the rule the retail grounds follow, with the retail forest, river, sea
and surf over your cells, the retail sky, pointer and the retail building of each base's type, all by reference to your disc (see
"Vanilla grounds" below). Its palette shows the tile set's own squares and offers only the kinds the set has a look for; the wall is a
"Blocks units" layer that shows the ground round it, and a battle id the set has no square for (your mod's arenas) gets a ground look
you pick. Its terrain list offers your mod's own arenas and those of the mods it requires; its checks warn about tile patterns the set
lacks, river cells as high as their banks, a wall on the straight line between two bases (units walk straight) and ground higher than
150 units (the map camera ends up inside the hill).

The game reads the terrain as cells, but you need not paint squares: the map shows the ground as the game draws it (the cell grid is an
overlay you can switch on), the terrain brush is round (a size in cells, an optional rough edge like the retail field and forest edges),
and roads, rivers and coasts are drawn as **curves** (clicks or a freehand line, on the map or on the ground in 3D, edited by their
points). The curves are kept in the stage project; the mod gets the cells they make (a road's and a river's by their width, a coast's
inside its shape) over the painted cells, a painted wall staying a wall. The river's water runs along the drawn line at the drawn width
and a coast's shoreline is the drawn line, so the rivers and seas in the game follow what you drew.

The stage can also be edited in 3D (View: **3D**), drawn the way the map draws it (every piece at scale 2, the donor's lights and fog at
day, evening or night): the terrain and height brushes paint on the ground under the pointer; a base's model is dragged on the ground
and turned by its heading with the handles, its radius drawn as a ring; scenery placements 1 to 8 take pieces of the disc from the
asset browser and are moved and turned by hand (written as `place.<n>.pos.<k>` and `place.<n>.rot_deg.<k>`, whole units and degrees;
the ground, the sky and the base models stay where the map puts them). **Look through the map camera** shows the stage as the player
sees it: the game's own camera at a point you pick (a mission's map opens on a base, turned 180, pitched -60.2 degrees, 500 units
away), with a warning where it would end up inside a hill. The **Props** tool places any number of models on the stage, one at a time
or with a scatter brush, and buildings among them turn their footprint into wall cells (see Props below). **Refused:** a terrain of the wrong size, a terrain cell
that names an arena no battle can use, stage 29 or more, scenery larger than the stage's room (pieces past it are left out).

**Painting a stage that plays well** (not checked yet):

* Units walk in straight lines: a gate in a wall must lie on the straight line between the bases on either side, or units stay stuck at
  the wall.
* Walls stop units but not fights: two teams can touch across a wall. The battle is then fought on the nearest open ground between
  them, whatever the wall's thickness. (The original game crashed when such a fight landed on a wall cell, which is why a terrain
  for a patched disc should keep walls one cell thick.)
* Keep heights below about 150 units: on higher ground the map camera ends up inside the hill.
* The Scripts tab's Map view does not show a new stage's bases yet: place a new mission's units by base number (`base` mode), not by
  dropping them on the map.
* Give every base the script sets up an owner, an attitude (0 to 5) and its gold: the Map view sets only the owner and the kind, so
  type `attitude=` and `value=` on the base's `.node` line (a neutral base: `owner=other`, `attitude=2`).
* Enemy teams can take a way round walls you lay out for them: see Enemy routes, next.

### Vanilla grounds and stages started from a retail one

**Start from a retail map:** `vanilla = 3` makes the new stage a copy of retail stage 3 by reference: its terrain, minimap, scenery,
bases, base names and descriptions all come from your disc, and you write only what you change. In the toolkit: Stages, **New > From a
game stage…**; paint, move bases, place props and swap pieces, and the tab writes the patch below for you:

    [new_stage.28]
    vanilla = 3                                          # any retail stage 0 to 22
    base.2.x = 150.0                                     # move a base (half the world position, as always)
    base.2.z = 120.0
    base.2.y = 20.94                                     # and give it the ground's height at its new place, or it floats
    base.2.name = "Moved Keep"
    terrain.cells = [[30, 50, 30, 89, 99], [40, 41, 0]]  # [row, column, id] or a rectangle [row0, column0, row1, column1, id]
    terrain.heights = [[45, 45, 30.0]]                   # grid points 0 to 90, heights in world units

Every piece you do not give stays the retail stage's (`scenery.<n>` replaces one). Changed cells change where units walk and fight, not
the picture: the minimap stays the retail one unless you give your own (the Mods tab warns), and the ground mesh is the retail one. The
toolkit gives a changed stage its own: the ground made again by the retail rule with the stage's own tiles (and its forest, river or sea
where your changes touch them) and a minimap of the patched terrain in the retail colours; a prop that blocks units adds its footprint to
`terrain.cells`.

**A ground that looks like the game's own:** a mod's model archive can take a texture's pixels from your disc (a `texture_refs` table
in the archive: "image 0 of `local:3:5`" is stage 3's tile atlas), so a generated ground wears the retail tiles with no game picture in
your mod. The texture slot in your archive must declare the same size and format as the disc's image; palette textures cannot be
referenced. How the retail grounds pick their tiles, and how their rivers, coasts, surf and forests are shaped (smooth centre lines and
shorelines over the cell grid), is in `vanilla-ground.md`; the toolkit's Stages tab makes such grounds (and the forest, river, sea and
surf pieces with their animations, in those shapes) for every new stage, and its Tiles tool picks a cell's square by hand where the
rule's choice does not suit.

**Beaches and bridges, as the retail maps have them:** a retail beach is plain wasteland cells along the sea (arena 4 for a battle there;
stages 0, 3 and 10 have sand on nearly every coastal cell, 2 to 3 cells deep), and a retail bridge is stage 14's piece 8 (one model with
its deck and sides) standing over a band of river cells (id 17, fought as arena 3) where a road meets a river; units cross rivers anywhere,
so a bridge is only the look. Without the toolkit: paint wasteland along your coast, and place the bridge as a prop
(`asset = "local:14:8"`, 180 x 100 world units at scale 1, its length along local x, its middle about 1,163 x 1,103 world units from its
origin: place it with `pos` = where you want the middle minus that offset turned by its `rot`, and stretch `scale`'s first number for a
wider river). The toolkit's Stages tab does both for you on a new stage (Stage page, **Beaches and bridges**, both on): it makes the sand
along every coast (a width in cells; only field becomes sand, never beside a road; a brush erases it where you like) and puts a bridge,
turned along the road and long enough for the river, wherever a road you paint crosses a river, with the road's cells under it turned
to river cells so the river runs on under it. The bridges go into the stage's own entry as its props (`[props.stage.<id>]`, group 19,
props 4032 on, in placement 8); each can be nudged, turned or removed, and Checks warns about a crossing at more than 30 degrees from
square or a river too wide for the bridge. **Refused:** a slot of another size or format, a reference to an empty or unknown piece or to an image
the piece lacks, `vanilla` naming a stage without a map (23 to 26), a patch cell outside the grid or with an id no battle can use.

## Enemy routes

The game finds no paths: an enemy team walks straight at its target, and one that hits a wall stays there for the rest of the mission. A
mod can give an enemy team **routes**, lists of points it walks through in turn, and several routes per team, one chosen at random when
the mission starts.

A worked example: in a mission y23 the enemy's unit 1 sits in a walled keep at (900, -900) whose only gate is in the south wall at
x 864 to 960. Straight at the player's camp in the south-west, it would stop at the keep's inner corner. Give it two ways out, through
the gate and then either along the west road or over the river bridge, in any `.toml` file of the mod's `data/` folder:

    [enemy_route.y23.1]
    route.0.points = [[912, -700], [912, -560], [-600, -500], [-900, 200], "base:1"]
    route.1.points = [[912, -700], [912, -560], [944, -150], [600, 600], "base:1"]
    route.1.weight = 2          # twice as likely as route 0 (default weight 1)

* `y23` names the mission as its script file is named (`y05`, `s03`, `j10`; a new mission may also be named by its `key`), `1` the enemy
  unit (`enemy.1` of the mission table, 0 to 7).
* A point is `[x, z]` in map units (-1408 to 1408; x east, z south; a terrain cell is 32 units, the map starts at -1440) or
  `"base:<n>"`, base n's position. Up to 8 routes a unit, up to 32 points a route.
* The team starts its route when its own AI first sends it out, leaves its base on the side toward the first point, and walks point to
  point with the game's own speed and collisions. Here the first two points take it through the gate: put a point just inside and one just
  outside a gate, each in the middle of it.
* A team whose AI keeps it at home (a garrison) never starts such a route: give the route `route.<n>.start = "mission"` and the team
  leaves its base on its own as soon as the mission's play starts (and again whenever it ends up in a base on the way, or comes back after
  a defeat). The route the team took decides, so routes of one team may differ in this.
* After the last point its own AI takes over (`route.<n>.after = "ai"`, the default); `"stay"` makes it stand at the last point, `"loop"`
  walks the route again (a patrol).
* A `"base:<n>"` point on a base of the enemy's own side is walked through: the team touches it and goes on to its next point (as the
  route's last point it garrisons there instead, unless the route loops). On a player or neutral base the team enters it (here it attacks
  the camp). Any other base a route's line passes close to is entered too, so keep lines clear of bases.
* On the way it fights whatever it meets, as usual; a team that survives goes on from the nearest remaining point it can see. A team that
  makes no progress for 5 seconds goes on to its next point. A beaten team that comes back walks its route again.
* The mod loader refuses a point on a wall cell, a point off the map, an unknown mission or unit, and warns about a line between two points
  that crosses a wall. `Settings > Developer > Show enemy routes` draws the routes over the map (the one each team took in yellow).

**With the toolkit:** Scripts tab, pick the mission, **Map** view, **Enemy routes**: pick an enemy unit beside the map (an empty slot of
the army is greyed), click on the map to add points (a click on a line inserts one), drag them, drop one into a base to make it
`"base:<n>"`, and set each route's weight, after and start rule. The checks run as you edit: the game's refusals (a point on a wall, a
bad weight, too many routes or points) and its warning (a line through a wall), and warnings the game does not give: the way from the
unit's start, lines that end at a base point, and a line that passes a base close enough to take the team in (a ring marks it). The map
marks what each base point does (walks through, garrisoned, enters) and whether the team waits for its AI. **Add routes to the patch**,
then **Mod folder…**: every mission's routes go into one `data/routes.toml` (a game mission by its script name, a new mission by its
`key`; the toolkit offers to set one); the `.fkp` and the patched image refuse routes. **Open from a mod folder…** reads them back.

Every rule and message: `enemy-routes.md`.

## Arenas

The 20 battle arenas (scenery, fog, the lights of three times of day, the battle camera) are tables like any other: `[arena.<n>]` with
`place.<n>.*`, `env.<time>.fog_*`, `env.<time>.light.<n>.*`, `cam_pos_*` and the cursor masks.

**With the toolkit:** Text & Data tab, the **Arenas** group (Scenery, Fog, Lights, Battle camera).

**Refused:** values that would hang or crash a battle as it starts. The battle camera's cursor masks must leave the camera somewhere to
go (row 1 needs a position 0 to 9, some row the start position, masks B and C a position 0 to 4); if two mods' masks only hang
together, the arena keeps the disc's. Wherever a battle takes its arena from a value (a terrain cell, a script's engagement command,
a card-menu duel), the value must be an arena that can hold a battle: 0 to 18, an arena your own mod defines (19 or 20 to 49,
below), an arena of a mod your `mod.ini` requires, or 0xFF for "the terrain's". Retail arena 19 has no camera and hangs, and there is no arena past 49.

### New arenas

A mod can add arenas 20 to 49 next to the retail ones, and take over the empty arena 19. A new arena starts as a copy of a retail arena
(its **donor**) or empty, takes scenery pieces from files of its own or from any retail arena or map, and every `[arena.<n>]` member:

    MyArena/
      data/arena.toml
      arena/rocks.dat                   a scenery piece of its own (a scene archive), any folder inside the mod

    # data/arena.toml
    [new_arena.20]
    donor = 1                           # start as a copy of arena 1 (scenery, lights, fog, camera)
    like = 1                            # behave like arena 1 where the game treats arenas specially (default: the donor)
    scenery.0 = "battle:1:0"            # piece 0 of arena 1's scenery
    scenery.1 = "arena/rocks.dat"       # a piece of your own
    scenery.2 = "local:5:3"             # a piece of a map stage's scenery
    env.2.fog_color = [200, 40, 40, 255]

Use it by its number: terrain cells of a stage, byte 11 of a script's engagement at a point, a new mission's script, or a challenge
duel's `scene_arg`. **like** picks the retail arena whose special cases it takes: the forest's terrain for the Adept abilities, the water rings on the map,
or the God arenas' (14, 17, 18) tint and camera. Without a donor the arena has no camera, so give it the cursor masks and camera
positions yourself. **Refused:** ids 0 to 18 (change those with `[arena.<n>]`) and past 49; a donor past 18; a piece that is not a scene
archive, or an empty reference; masks that would hang the battle. Pieces past the scene buffer (32 MB for all of them) are left
out with a message. When two mods define the same arena, the later one wins entry by entry, and the Mods tab lists the conflict. Full
reference: [new-arenas.md](new-arenas.md).

**With the toolkit:** the New arenas tab: **New arena…** (a free id 19 to 49 and the donor), **like**, the scenery placements (a piece
of a retail arena or stage by reference, or a scene archive of your own), every fog, light and camera member, the cursor mask rule
checked as you edit (column 2 for a `like` of 14, 17 or 18). **Add required mod…** reads another mod's arenas and puts its folder name
into `requires`. The Stages painter, the Scripts checker and the challenge duels of Text & Data then take your arenas.

The tab edits the arena in a 3D view drawn the way a battle draws it, by day, in the evening or at night:

* **Placements.** Click a piece (or pick it in the Outliner) and move or turn it with the handles, or type its place and turn; they are
  written as the same `place.<n>.pos` and `place.<n>.rot_deg` members, in whole units and whole degrees (the battle draws scenery at its
  own size, so a placement has no scale). Grid, ground and angle snapping, several pieces at once, duplicate, undo and redo.
* **Pieces from the disc.** The Assets browser shows every arena piece, stage piece, base building (named by its type), cut-scene model
  and monster with a thumbnail, and your mod's own scene archives; drag a piece into the view or double-click it to fill a placement.
  A placement takes a whole arena or stage piece or a file of your own; single meshes, monsters and cut-scene models are placed as
  props (see [Props](#props)).
* **Overlays.** Where the six monsters stand in a battle (pick monsters to see them there); the battle camera's positions, which you can
  drag, with a grid of their cursor-mask cells and a **Look through it** view: the camera where the battle puts it (a grid position sets
  only the direction from the camera's centre; the battle keeps the eye 160 units from it, more in the God arenas), the game's field of
  view and its 4:3 picture; the eight lights as markers you can drag, with their type and colour; the fog of the time of day, live.
* **The game's arenas** 0 to 18 can be shown read only, as a reference. A meter on the top line of the Assets tray (under the view)
  counts the scenery bytes against the
  0x1D0000-byte buffer.

**Another mod's arenas.** A mod names its own arenas, and the arenas of the mods its `mod.ini` requires. An "arena pack" defines the
arenas; a "mission pack" with `requires = ArenaPack` paints them on its terrain and uses them in its scripts and duels:

    mods/
      ArenaPack/data/arena.toml          [new_arena.20] ... [new_arena.25]
      MissionPack/mod.ini                requires = ArenaPack
      MissionPack/files/map027_map_027.dat   terrain cells holding 20 to 25

The arena pack loads first, whatever the order in the list. Without the line, another mod's arena is refused as if it did not exist,
and the message names the mod that defines it ("add `requires = ArenaPack`"). When the arena pack is not installed, or is switched
off in the Mods tab, the mission pack's entries that use its arenas are refused (a terrain file, a script, a duel; each with a line
saying the arena pack is not installed or is disabled) and the rest of the mission pack loads. Two mods that require each other both
load; the Mods tab lists the cycle.

## Props

Props are disc assets placed by hand on an arena or a map stage, as many as you like within the limits below: arena and stage pieces,
the base buildings, cut-scene models, monsters, single meshes of a piece, or scene archives of your own, each with a position, a turn
and a scale per axis. They work on the retail arenas (0 to 18) and stages (0 to 22) as well as on new ones. Props are grouped; each
group fills one free scenery placement of the place, and its props share the assets they use (twenty copies of a building cost one
building):

    MyProps/
      data/props.toml
      props/rock.dat                    a prop of your own (a scene archive), any folder inside the mod

    # data/props.toml
    [props.arena.6]                     # props.arena.0-49, props.stage.0-28
    prop.0.asset = "local:0:12"         # piece 12 of stage 0: a windmill village (a base building)
    prop.0.pos = [100, 0, 100]          # world units
    prop.0.rot = [0, 45, 0]             # degrees
    prop.0.scale = 0.5                  # one number, or [x, y, z]
    prop.1.asset = "local:0:12"         # a second copy of the same village
    prop.1.pos = [-100, 0, 100]
    prop.1.scale = [0.5, 0.8, 0.5]
    prop.2.asset = "battle:6:2"         # arena 6's castle ...
    prop.2.part = 3                     # ... only its mesh number 3
    prop.2.group = 1
    prop.3.asset = "monster:24"         # a monster (it plays its idle animation)
    prop.3.pos = [0, 0, -120]
    prop.3.group = 1
    prop.4.asset = "props/rock.dat"
    prop.4.group = 2
    group.1.show = [false, true, true]  # day, evening, night (default: all three)
    group.2.place = 9                   # the placement it fills (default: the first free one)
    group.2.fog = false                 # default true
    group.2.shadow = true               # default false

**Assets:** `battle:<arena>:<piece>` (arenas 0 to 18), `local:<stage>:<piece>` (stages 0 to 26), `scene:<n>` (the 24 cut-scene models,
0 to 23), `monster:<id>` (0 to 186), or a file of your mod. Arena pieces are modelled where they stand in their arena, so a piece at
position 0 lands where its arena has it; the base buildings (`local:<stage>:10` to `17`) and monsters are modelled around their own
centre. On a map stage the positions are the map's world units, and a prop at scale 1 has the size the map gives its own pieces. A battle
is small: the monsters stand within about 100 units of the centre.

**Placements:** a group takes a free placement (one without a piece; on a map 0 to 8 and 18, the others have fixed jobs). To put a group
where a piece is, give `group.<g>.place` and `group.<g>.replace = true`; the piece is then left out. The free placements of every retail
place are listed in [props.md](props.md).

**Several mods** on one place add up: each mod's props are its own. When two mods ask for the same placement, the second group takes the
next free one and the Mods tab lists the conflict.

**Refused, with a line in the Mods tab:** an asset the disc does not have (an empty piece), a missing file or one that is not a scene
archive; a part the asset does not have, or one that cannot stand alone (a mesh skinned to other joints); a placement that holds a piece
without `replace`; a group with no free placement left; a place whose scenery would pass the scene buffer; props past the limits.

**With the toolkit:** props on arenas are made in the **New arenas** tab, on the game's arenas 0 to 18 (pick one under **The game's**:
its own pieces stay locked) and on the mod's new arenas. Set **Assets become** to **Props** (on the Inspector's **Tool** page, at the
right) and place anything from the Assets browser: whole pieces,
a single mesh (the meshes that cannot stand alone are greyed with the reason), monsters, cut-scene models, or a model file of your own
(**Add file…**, copied into `props/`; or **Add glTF…**, below). A drop puts the bottom middle of the model's box on the ground where you drop it, and the handles
stand on its visible middle, so arena pieces modelled far from their origin land where you put them; the offset goes into `pos`. Move,
turn and scale with the handles (snapping, duplicate, undo); the **Props** frame (also on the Tool page) makes and names groups, moves
props into them and sets
each group's placement, replace, times of day, fog and shadow, with the arena's free placements listed. The checks above are made live
(the Checks summary at the right end of the view bar, with **Go to** for each problem), with a meter for each limit and the scene buffer
on the Assets tray's top line, the display lists among them ("Display lists 7.8 of 8 MB"): past 8 MB one warning names how many props
the game would leave out and which, and **Go to** selects the first of them. The mod folder output writes `data/props.toml` (prop numbers stay as they were made,
group names as comments) and the model files; **Open mod folder…** reads them back. `--dump-data` writes the installed props into
`new_content.toml`.

Props on map stages are made in the **Stages** tab's 3D view with the **Props** tool, on a new stage or on one of the game's stages 0 to 22
(pick it under **Reference**: its pieces and terrain stay read only), with the same browser, handles, groups, checks and meters. A drop
stands the prop on the terrain. **Scatter** paints props of one or a few assets on the ground with a brush (radius, density, size range,
random turn; **Erase** takes them out; one undo step per stroke; past a limit the stroke stops with the reason). Both tabs edit one set of
props, so one mod folder gets one `data/props.toml`.

**Models of your own from glTF:** in either tab, **Add glTF…** on the Assets tray's **Mod** line takes a `.gltf` (with its `.bin` and
pictures) or a `.glb`, made in Blender or any other program, and converts it into a model file of the mod, `props/<name>.dat`, which it
places as a prop; from then on it is an asset like the others (place it again, pick one of its meshes, scale it). It takes the node
tree, the meshes with their base colour textures (PNG or JPEG, embedded or beside the file), base colour, vertex colours, alpha mode
(opaque, cut out, translucent) and double-sidedness, and the model is lit like the game's scenery. It is static: animations, skins
(drawn in their rest pose), morph targets, cameras and lights are left out, each with a line in the conversion report. **1 m of the
model is 10 units** by default (a 1 m crate is 10 units; a base building is about 90 x 44 x 60, a monster about 25 tall); a picked
file's **Scale** changes that, and **Textures** picks CMPR (opaque) or RGB5A3 (with alpha) by itself or one format for all. The report
names each texture with its format and size, the display-list bytes the model costs every frame, and warnings for what the game would
leave out (more than 2,048 meshes, 8,192 joints or 8 MB of display lists in one model). After an edit, **Re-import** (beside **Place**)
converts the same file again and every prop that uses it shows the new model. The mod folder holds no path of your computer:
`data/props.toml` keeps only the conversion's options as a comment the game skips (`# gltf "props/crate.dat" scale=10 ...`); the toolkit
remembers where each file came from in its own user folder (and a stage project keeps it too), and for a mod folder from elsewhere
Re-import asks for the glTF. From the command line: `fk_toolkit --gltf-prop crate.glb --prop-out crate.dat`.

**Props that stop units:** props are scenery and stop no unit by themselves; units are stopped by wall cells of the terrain. On a new
stage the Stages tab turns the footprint of a prop that **blocks units** (its box at its place, size and turn about the vertical) into
wall cells of the terrain file it writes: on by default for the game's buildings (every base building model), off for everything else,
switched per prop. The cells follow the prop as it moves, turns, grows or goes, and the tab's walk check sees them (a building on the
straight line between two bases stops a team sent from one to the other, as the game does). The toolkit keeps a prop's own setting as a
comment, `# prop.<n>.blocks = true`, which the game skips. On the game's own stages the terrain is the disc's and cannot be changed by a
mod, so props there stop no unit.

## New monsters

Up to 9,809 monsters (all mods together) can be added without replacing one. Each starts as a copy of a roster monster, its **donor** (stats, texts, model,
picture, sounds, attack effect); the mod changes what it wants.

    MyMonsters/
      data/monsters.toml
      monsters/drake/model.dat          optional: a model of its own (a monster model archive, at most 512 KB)
      monsters/drake/picture.tpl        optional: a card picture of its own (96 x 96)

    # data/monsters.toml
    [new_monster.mymonsters_fire_drake]   # the key: start it with your mod's name and never change it
    donor = 6                             # Red-Eyes B. Dragon
    name = "Fire Drake"
    base_hp = 4321
    base_atk = 3210
    battle_art_name = "Drake Blast"
    book_order = 200                      # where the card menu sorts it
    # id = 5000                           # a fixed id, for a script that gives the monster
    # model = "monsters/drake/model.dat"
    # picture = "monsters/drake/picture.tpl"

Every member of `[monster.N]` works here. Without `id` the game gives the lowest free id when it loads the mods, so ids can change when
mods are added or removed; saves find the monster by its key. Fixed ids run from 187 to 9999, except 255, 439, 530 and 531, which are
reserved: pick a range of your own (for example 5000 to 5099) so mods rarely clash. `book_order`, the number in the grid cell and the
default sort, can be 0 to 9999. A monster with its own `model` gets a card number of its own: the `card_number` you give if no other
monster has it, otherwise a free one (card numbers are not saved). In challenge mode a monster is owned from the start when its donor is; in
a story, a script gives it: `give mode=monster id=0xC0 level=1 popup=0` in a mission script, with a fixed `id`. Start units, mission enemies and challenge duels may also use a new monster's id when an installed mod defines it (otherwise that entry is skipped with a log line).

**Long monster grids.** With many new monsters the Team Make Up and challenge grid gets long (9,986 entries with every id used).
Page Up / Page Down move a screen, Home / End go to the first and last monster, and typing a number goes to it in the active sort: in
book order the cell number (`book_order`), in level order the level, and in HP, ATK, DEF and energy order (highest first) the first
monster at or below it. Enter or a short pause confirms, Esc cancels. On a gamepad, Z with the main stick up or down pages ten times as
far, and Z with the stick sideways goes to the first or last monster. Give new monsters distinct `book_order` values so the grid's
numbers, and "go to number", stay useful. Settings: Controls > Card menu jumps.

**With the toolkit:** the New monsters tab: **New monster…** (pick the donor), key, id (automatic or fixed), texts, every member, a model
(the Import tab's **New monster** button, or a `.dat` file) and a picture (a PNG); its checks show what the game would refuse. The
Scripts tab then knows every new monster with a fixed id by name. **Open mod folder…** reads a mod's new monsters back. Ids run from
187 to 9999 (the id picker shows the reserved ids as unavailable). Scripts name monsters by id: the give command takes any id, while
the remove and enemy-squad commands store a byte and use an extended form for ids above 255, which the Scripts tab writes and reads for
you. Start units, mission enemies and challenge duels in Text & Data take a new monster with a fixed id too (mod folder only).

**Refused:** a key that is not 1 to 47 letters, digits, `_` and `-`; a donor that is not a roster monster (0 to 176); an id outside 187
to 9999, a reserved id, or one another monster already holds; a model or picture larger than its room or unreadable; any member the tables refuse.
**Not possible yet:** their own sounds, and battle combinations and fusions with them. **Saves:** removing a monster's mod takes it out of the roster and
the formations of a save; the rest of the save loads. Saves are 37 blocks since the larger monster list: an older save is converted
when the game starts, and the original is kept in `Card A/_backup/`.

## Attack effects and effect skins

A monster can play another monster's basic-attack effect, and an **effect skin** gives a monster's attack effects pictures of their own
and a colour tint:

    # data/skins.toml
    [effect_skin.greendragon_green]
    texture.45 = "skins/green/beam45.png"   # battle effect texture 45, while the effect runs
    tint = [90, 255, 140]                   # multiply red, green, blue (255 = unchanged); a 4th value multiplies alpha
    # hue = 120                             # turn the colours' hue (-180 to 180 degrees)
    # tint_models = false                   # leave the see-through copies of monster models untinted

    [monster.67]
    basic_effect = 172                      # play the effect of module 172 (Blue-Eyes White Dragon's beam)
    effect_skin = "greendragon_green"

A new monster takes `basic_effect` and `effect_skin` in its own `[new_monster.<key>]` section. `fx_module` (the Special's
effect) is a normal monster member.

**With the toolkit:** the Effect skins tab: a skin's tint, hue and flags, the 66 effect textures with the disc's beside yours (**Save
original…** gives a PNG to start from), and a row per monster with its basic-attack module and skin. **Refused:** a texture number
outside 0 to 65, a picture that is not a PNG, over 8 MB or whose sides are not powers of two from 4 to 1024, a tint outside 0 to 255, a
module past 186. A skin no installed mod defines leaves the monster with its own effects (a message says so). New effects are not
possible: effects are program code.

## Movies

`files/Movie/fka_opmv.thp` (the opening) and `fka_trial.thp` replace the movies; any size, in the THP format of the disc's movies. The
toolkit carries one as a whole file (Patch tab, **Replace file…**). **Refused:** a movie whose frames do not fit the memory behind the
player (about 600 KB a frame at most), or whose frames or sound run past their buffers.

## Limits

* Mods are data only: no new program code, no new effects, no new commands for scripts or cut-scenes.
* 9,809 new monsters, 31 new arenas (19 to 49), 16 new missions a story, six new or replaced map stages (23 to 28), 255 cut-scenes,
  the mod's own message numbers 0x4000 to 0x7FFF.
* Props, per place and all mods together: 512 props, 16 of them monsters, 2,048 meshes, 8 MB of display lists (the geometry drawn every frame: 47 copies of arena 1's tree ring, far more of a small piece) and 8,192 joints; one group per free placement;
  the place's scenery (its pieces and the groups' models) within 32 MB.
* Enemy routes: 8 routes an enemy unit, 32 points a route, weights 1 to 1000; enemy units only.
* Texture references take the disc's scenery pieces as sources, 64 a file, no palette textures; a `vanilla` stage starts from one of the retail stages 0 to 22, and its pieces can be replaced but not removed.
* New monsters borrow their donor's sounds.
* The hub map's picture is the disc's; a new mission can add location icons with the disc's icon pictures.
* A file that changes a table's layout is not possible; files the game reads into fixed buffers keep their sizes.

## Full references

For every member, rule and message, in the game's documentation folder (`docs/`):

* `mods.md`: files and records (stage 1), tables, text, cut-scenes and the record checks (stage 2), new monsters (stage 3), effect
  skins (stage 3b), and the arena values the game refuses.
* `new-missions.md`: new missions, keys, hub icons, text numbering and saves.
* `new-maps.md`: new map stages, the terrain format, pieces and bases.
* `new-arenas.md`: new arenas, `like`, the arena check and the arenas of required mods.
* `props.md`: props, the combined models, the free placements of every retail place, the limits and the checks.
* `vanilla-ground.md`: how the retail grounds are built, texture references, stages started from a retail one, and the checks.
* `enemy-routes.md`: enemy routes, the random choice, what a team does after a battle or when stuck, and the checks.
* `monster-limit.md`: the monster ids, reserved ids, card numbers and the save format behind the 9,809-monster limit.
* `input.md`: the card menu jumps ("Card menu jumps").
* The toolkit's own guides: `README.md` ("Making a mod" and each tab), `SCRIPTS.md`, `EVENTS.md`, `DATA.md`, `IMPORT.md`, `STAGES.md`.
