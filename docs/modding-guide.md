# Modding guide

How to mod Yu-Gi-Oh! The Falsebound Kingdom on PC: what a mod can change, how to make each kind by hand and with the Falsebound Kingdom
Toolkit, and what the game refuses. You need the game, your own disc image and the toolkit; no source code.

A mod is a folder of files. It never changes your disc image, and nothing in it is ever run: models, pictures, scripts and tables are
data the game reads instead of the disc's. The game checks what it can before it uses a mod and refuses the rest with a message, but a
crafted file can still crash it: install only mods you trust.

Contents: [Getting started](#getting-started) · [Replacing files](#replacing-files) · [Models, pictures and other records](#models-pictures-and-other-records)
· [Stats and tables](#stats-and-tables) · [Text](#text) · [Cut-scenes](#cut-scenes) · [Mission scripts](#mission-scripts) ·
[New missions](#new-missions) · [New map stages](#new-map-stages) · [Arenas](#arenas) · [New monsters](#new-monsters) ·
[Attack effects and effect skins](#attack-effects-and-effect-skins) · [Movies](#movies) · [Limits](#limits) · [Coming](#coming) ·
[Full references](#full-references)

## Getting started

**The mods folder.** `mods/` next to `yugioh_fk.exe` (or, when that folder cannot be written, the per-user folder; the Help tab of the
settings menu names the folder in use). Press **F1** for the settings menu; its **Mods** tab has **Open mods folder**.

**A mod is one folder** inside it. The folder's name is the mod's name; a name that starts with `.` or `_` is skipped (a place for work
in progress). Inside:

    mods/
      MyMod/
        mod.ini        optional: name = ..., author = ..., version = ..., description = ...  (# starts a comment)
        files/         files and records that replace the disc's, at their disc paths
        data/          table, text and other edits (*.toml files, read in alphabetical order) and data/events.bin
        ...            any other folders the data files name (missions/, monsters/, skins/, a stage's pieces)

`data/*.toml` files are TOML: `[section]` headers and `key = value` lines, numbers in decimal or `0x..`, strings in quotes, `#`
comments.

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

The game's tables (monsters, skill cards, marshals, growth and experience, affinities, arenas and stages, missions with their enemy
armies, start units, the card menu's duels) take edits by section and member:

    # data/monsters.toml
    [monster.0]
    base_hp = 4321
    base_atk = 3210
    name = "Mystic Whale"
    trait.0.name = "Sea Lord"

    [exp]
    level.5 = 200

A member left out keeps the disc's value. The names are the ones `--dump-data` writes and the toolkit shows in each column's tooltip.

**With the toolkit:** Text & Data tab: edit the cells, **Add to patch**, **Mod folder…** (written as `data/toolkit_edits.toml`).
**Export edits…** writes the same file to share.

**Refused:** an unknown table, element or member (the message lists the real names), a value of the wrong type or outside its range, a
special attack module that names no effect, a monster or stage number past the table (use [new monsters](#new-monsters) and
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
conditions) for a story; the Mission view edits its table entry, enemy army, own lines, key and hub icons; the Map view places units.
The script list then shows the new mission next to the story's ending under the same number (Yugi's ending `Y23.lsc` and a new
`y23.lsc`): in the game the ending moves after the new missions. Write it with **Mod folder…** only.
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

**With the toolkit:** the Stages tab paints terrain and heights, places the eight bases with their names, generates the scenery and the
minimap, checks the stage live and writes all of it (its guide `STAGES.md`). **Refused:** a terrain of the wrong size, a terrain cell
that names an arena no battle can use, stage 29 or more, scenery larger than the stage's room (pieces past it are left out).

**Painting a stage that plays well** (not checked yet):

* Units walk in straight lines: a gate in a wall must lie on the straight line between the bases on either side, or units stay stuck at
  the wall.
* Keep walls one cell thick. Walls stop units but not fights, and a fight across a wall two cells thick can crash the battle.
* Keep heights below about 150 units: on higher ground the map camera ends up inside the hill.
* The Scripts tab's Map view does not show a new stage's bases yet: place a new mission's units by base number (`base` mode), not by
  dropping them on the map.
* Give every base the script sets up an owner, an attitude (0 to 5) and its gold: the Map view sets only the owner and the kind, so
  type `attitude=` and `value=` on the base's `.node` line (a neutral base: `owner=other`, `attitude=2`).

## Arenas

The 20 battle arenas (scenery, fog, the lights of three times of day, the battle camera) are tables like any other: `[arena.<n>]` with
`place.<n>.*`, `env.<time>.fog_*`, `env.<time>.light.<n>.*`, `cam_pos_*` and the cursor masks.

**With the toolkit:** Text & Data tab, the **Arenas** group (Scenery, Fog, Lights, Battle camera).

**Refused:** values that would hang or crash a battle as it starts. The battle camera's cursor masks must leave the camera somewhere to
go (row 1 needs a position 0 to 9, some row the start position, masks B and C a position 0 to 4); if two mods' masks only hang
together, the arena keeps the disc's. Wherever a battle takes its arena from a value (a terrain cell, a script's engagement command,
a card-menu duel), the value must be an arena that can hold a battle: 0 to 18 (arena 19 has no camera and hangs; 20 and more crash), or
0xFF for "the terrain's".

## New monsters

Up to 68 monsters can be added without replacing one. Each starts as a copy of a roster monster, its **donor** (stats, texts, model,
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
    special1_name = "Drake Blast"
    book_order = 200                      # where the card menu sorts it
    # id = 0xC0                           # a fixed id, for a script that gives the monster
    # model = "monsters/drake/model.dat"
    # picture = "monsters/drake/picture.tpl"

Every member of `[monster.N]` works here. Without `id` the game gives the lowest free id when it loads the mods, so ids can change when
mods are added or removed; saves find the monster by its key. In challenge mode a monster is owned from the start when its donor is; in
a story, a script gives it: `give mode=monster id=0xC0 level=1 popup=0` in a mission script, with a fixed `id`.

**With the toolkit:** the New monsters tab: **New monster…** (pick the donor), key, id (automatic or fixed), texts, every member, a model
(the Import tab's **New monster** button, or a `.dat` file) and a picture (a PNG); its checks show what the game would refuse. The
Scripts tab then knows every new monster with a fixed id by name. **Open mod folder…** reads a mod's new monsters back.

**Refused:** a key that is not 1 to 47 letters, digits, `_` and `-`; a donor that is not a roster monster (0 to 176); an id outside 0xBB
to 0xFE or one another monster already holds; a model or picture larger than its room or unreadable; any member the tables refuse.
**Not possible yet:** new monsters in a mission's enemy army or a story's start units (a script's enemy squad command can field them),
their own sounds, and battle combinations and fusions with them. **Saves:** removing a monster's mod takes it out of the roster and
the formations of a save; the rest of the save loads.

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

A new monster takes `basic_effect` and `effect_skin` in its own `[new_monster.<key>]` section. `fx_module` (the special attack's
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
* 68 new monsters, 16 new missions a story, six new or replaced map stages (23 to 28), 255 cut-scenes, the mod's own message numbers
  0x4000 to 0x7FFF.
* New monsters cannot join enemy armies or start units through the tables, and borrow their donor's sounds.
* The hub map's picture is the disc's; a new mission can add location icons with the disc's icon pictures.
* A file that changes a table's layout is not possible; files the game reads into fixed buffers keep their sizes.

## Coming

* New arenas, and arena 19 made usable.
* More new monsters than 68.

## Full references

For every member, rule and message, in the game's documentation folder (`port/docs/`):

* `mods.md`: files and records (stage 1), tables, text, cut-scenes and the record checks (stage 2), new monsters (stage 3), effect
  skins (stage 3b), and the arena values the game refuses.
* `new-missions.md`: new missions, keys, hub icons, text numbering and saves.
* `new-maps.md`: new map stages, the terrain format, pieces and bases.
* The toolkit's own guides: `README.md` ("Making a mod" and each tab), `SCRIPTS.md`, `EVENTS.md`, `DATA.md`, `IMPORT.md`, `STAGES.md`.
