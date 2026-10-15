# fk_modelview: model viewer and extractor (stage 1, 2026-10-15)

A separate program, not part of the game port (`yugioh_fk.exe` links none of it). It reads the user's own disc image, lists every
model archive and texture file, draws a model with the game's own HSD library through Aurora, plays its animations, and exports
glTF 2.0 and PNG. Everything lives in `port/modelview/`; the decomp never references it.

## Build and run

    python port/tools/pcbuild.py --build-dir <dir> --aurora <aurora checkout> --dol <main.dol> configure
    python port/tools/pcbuild.py --build-dir <dir> build fk_modelview

(`--dol` is only needed because the port's CMake file asks for it; the viewer reads the DOL from the disc.) Windows, clang-cl, same
Aurora checkout as the port. Run it with a disc image:

    fk_modelview.exe --disc <GYFEA4 iso> [--window-pos X,Y] [--window WxH] [--user-dir <scratch>] [--out <folder>]

The window opens where `--window-pos` says (test runs use the second monitor, `2080,100`). `--user-dir` is Aurora's user path (ImGui
state); the viewer never touches a memory card. The disc is checked: game id `GYFEA4` and the SHA-1 of its `main.dol`
(`1fad2150196a99221f9f52bf748eb25b17076825`); `--no-verify` turns the checks into warnings.

| Option | What it does |
|---|---|
| `--list` | print the catalogue (904 entries), no window |
| `--text <id,..>` | print messages of the game's text bank (monster names are message `id + 0xB7`) |
| `--info <sel,..>` | print what archives hold (joints, DObjs, PObjs, textures, animation sets with frame counts, rest-pose bounds), no window. `sel` is a monster id or `group:id` (1 event scenes, 2 arena pieces `arena*100+piece`, 3 stage pieces) |
| `--select <sel>` | open an entry at start (`monster:0x1C`, `2:603`, `5:28` for picture 28...) |
| `--export-all <dir>` | export every monster to glTF + PNG, then exit (a small window is open while it runs: HSD needs the renderer's memory) |
| `--export-ids a,b` / `--export-groups g,g` | restrict `--export-all` to ids / export other groups (1, 2, 3) |
| `--export-dir <dir>` (alias `--out`) | the panel's export folder for this run; not remembered unless the user changes it in the panel |
| `--test-ui <a,..>` | test hook: runs panel actions (`model`, `modeltex`, `tpl`, `allmonsters`, `alltextures`, `browse`) without clicks and exits; `MV_TEST_PICK=<folder>` (or `cancel`) answers the folder picker like the dialog would, from another thread |
| `--no-anim`, `--fps N` | without animations / baked at N samples per second of game time (default 30) |
| `--export-textures <dir>` | every TPL file of the disc and every model's textures as PNG |
| `--screenshot <png> --select S` | draw the entry once and save the window as PNG, then exit; `--screenshot-dir <dir> --shot-ids a,b,..` one PNG per monster |
| `--shot-yaw/--shot-pitch/--shot-set/--shot-frame/--shot-no-grid/--shot-ui/--follow` | camera, pose, grid, panel and follow-the-pose camera for screenshots |
| `--import <gltf> --donor <id> --import-out <dat>` | model import onto a donor's skeleton and animations (`port/modelview/IMPORT.md`); `--tex-format`, `--keep-matanim`; with `--screenshot` the result is drawn |
| `--override <id>=<file.dat>` | show this archive for monster `<id>` instead of the disc's (repeatable) |
| `--roundtrip <ids\|all>`, `--roundtrip-groups g,g` | archive writer test: write back byte for byte, and with every block moved (no window) |
| `--arcdump <sel>` | joints, DObjs, PObjs, vertex formats and envelopes of an archive as the importer sees them |

The screenshot is the window as the compositor shows it (PrintWindow, the same capture as `yugioh_fk --shot`); a capture the compositor
has not updated yet is one flat colour and is repeated up to six times.

## What it shows

* **Catalogue.** `Model/MONSTER.MRG` by id with the name from the DOL's text bank (187 records, `0x00-0xBA`), `Model/SCENE.MRG` (24 event
  scene models), the scenery of the battle arenas (`BATTLEnn.MRG`, 20 pieces per arena) and map stages (`LOCALnn.MRG`), 601 model
  archives in all; and the TPL files of `Texture/*.MRG` (303 images: system, monster pictures, minimaps, event, effect, general, base).
  The layouts are the game's (offset tables in the DOL, read from the disc's `main.dol` at the USA addresses; `docs/game-engine.md`
  5.1); the same table the port's mod loader checks against the disc (`port/src/port_mods_layouts.c`).
* **Viewer.** The archive is converted to host layout by the port's own converter (`dat_convert`, the descriptors generated from the
  `DAT_*` annotations, `dat-generator.md`), HSD builds the joint tree exactly as `model.c` does (one root, the joint tree of each model set
  as a child), and `HSD_JObjDispAll` draws it in the opaque and translucent passes through Aurora, with HSD's own materials and TEV. The
  camera orbits (left drag), pans (right or middle drag) and zooms (wheel) with the mouse inside the window only (ImGui sees the events first;
  nothing is grabbed or hidden). The viewer's own lights: an ambient light and one infinite light (sliders, optionally following the camera),
  not the lights of any game scene. Options: lit/flat, grid, translucent pass, background colour, field of view, follow-the-pose camera.
* **Animations.** The archive carries them: `ModelSetDesc.anim[set]`, `matanim[set]`, `shapeanim[set]` for up to nine sets (the game's
  animation ids). The panel lists the sets with their frame counts (the longest frame of any of the three lists, as `fn_8009AF68`
  measures them), plays one at 30 frames per second with a speed slider or scrubs it, and shows the rest pose of the file. What a set *means* is up to the
  game (`model.c`: set 0 is the idle loop; sets 3 and 4 fall back to 1 and 0 when `MonsterDef.slot_mask` bits 1 and 0 are clear; sets 5 and 6 end in 4); the
  viewer does not name them. Camera and light animations of an archive are not played.
* **Export folder.** The panel has an "Export folder" field (editable), a "Browse..." button and an "Open folder" button. Browse opens the native Windows folder
  picker (`SDL_ShowOpenFolderDialog` through Aurora's SDL, parented to the viewer window). The dialog answers asynchronously: the callback only stores the answer under a mutex
  and the main loop takes it, so nothing touches the viewer from the dialog's thread. The buttons "glTF (this model)", "Textures (this model)", "Images of this texture file",
  "All monsters (glTF)" and "All textures (PNG)" write into that folder and nowhere else; with no folder chosen yet they open the picker first and run when a folder
  comes back (cancelling exports nothing and says so). A folder that cannot be created or written (the viewer creates it, then writes and deletes a probe file) is refused
  with the system's reason, and so is a folder name the exporter cannot write (it opens files with the system code page). The result stays in the panel: folder, file or image
  count, failures (the first three for a batch). The last folder that worked is remembered in `fk_modelview.ini` in the viewer's user dir (`--user-dir`, else Aurora's per-user
  folder of this program), one line `export_dir=<folder>`; `--export-dir` overrides it for a run without changing the file. Batch buttons run one archive per frame with progress in
  the panel (all monsters: 187 glTF sets; all textures: 8,227 PNGs). The CLI exports keep their explicit paths.
* **Texture files.** A TPL entry shows its images (any GX format, I4 to CMPR, C4/C8 palettes) in the window and exports them.

Environment: `MV_DEBUG=1` prints the camera and viewport of the first frames.

Not done in stage 1: wireframe (Aurora has no polygon mode; stage 2 can draw the decoded triangles as lines), the lights and fog of the archives, the
game's per-scene lights and camera, sound.

## What the glTF export contains

`<dir>/monster_042.gltf` + `.bin` + `monster_042_tex<N>.png` (scenery: `battle06_03`, `local12_00`, event scenes `scene_04`). Built from the converted
descriptors, with HSD's own matrices where the descriptor is not enough:

* **Skeleton**: one node per joint (`joint_N`), rest pose from HSD's world matrices decomposed into translation, rotation and scale (this includes the IK
  joints, effectors and classical scaling that the plain translation/Euler/scale of the file do not reproduce). Instance joints get a copy of the tree they
  show. Node `extras` carry the HSD flags and a `hidden` mark (hidden joints' meshes are not exported).
* **Meshes**: every PObj is one primitive (display list decoded: quads, triangles, strips and fans to triangle lists; vertices de-duplicated by their
  raw record) with `POSITION` (min/max), `NORMAL`, `TEXCOORD_0`, `COLOR_0` where the material takes the vertex colour. Rigid PObjs hang off their joint's
  node. Envelope PObjs are skinned: `JOINTS_0`/`WEIGHTS_0` (the four heaviest, renormalised; `dropped_weights` counts envelopes with more), one skin whose
  joints are all the nodes, and the inverse bind matrices of the file (joints without one get the inverse of their rest matrix). Vertices that HSD
  skins with the joint's own matrix (first weight 1 on the skeleton root) are moved into the space the inverse bind matrix expects; the extra matrix HSD
  applies to a DObj on a non-root joint is baked at the rest pose (55 of the 187 monsters have such DObjs; an animation that moves that joint relative to the
  skeleton is not reproduced).
* **Materials**: base colour factor from the material's diffuse colour and alpha, the first UV texture layer as `baseColorTexture` with its wrap modes,
  `BLEND` for the translucent render flag, `MASK` for alpha cut-out joints, `doubleSided` unless the PObj culls back faces. The other TEV layers (toon,
  shadow, reflection, extra textures), texture transforms and the render flags are in the material's `extras`, not applied.
* **Animations** (default on, `--no-anim` off): every animation set as one clip, baked at `--fps` samples per second from HSD's matrices after
  `HSD_JObjAnimAll` (translation, rotation, scale per joint; joints that never change get no channel). Shape animations (morph targets), material and
  texture animations and the archive's camera and light animations are not exported.
* **Textures**: PNG, 8-bit RGBA, real compression; I4/I8 decode as grey with alpha = intensity (as the GPU), palettes and CMPR are handled. A texture is
  written once per archive image.

## Verification (2026-10-15)

* **All 187 monsters, 24 event scenes and 390 scenery pieces export without failure** (601 model archives; 715,000 vertices and 1.06 million triangles in the
  monsters alone, 704 animation clips) and pass a structural check with `pygltflib` (accessors inside their views, `POSITION` bounds equal to the data, indices
  in range, joint indices inside the skin, weights summing to 1, no cycles, images decode, animation samplers valid).
* **Geometry and skinning against the renderer.** For 21 monsters the exported rest pose was skinned in numpy, projected with the viewer's camera and
  compared with the viewer's own render of the same archive (HSD, lit): the triangle mask of the glTF and the drawn pixels agree with an intersection-over-union of
  91 to 99.6% for 19 of them, 82.5% for Dark Witch (IK; her skirt is exported but not drawn by HSD at the rest pose) and 87.9% for Alpha the Magnet Warrior. This is
  what found the instance joints, the weight-1 skin matrices, the IK joints and the non-root envelope matrix (each was a visible hole before it was fixed).
* **Textures and UVs.** The glTF rasterised with its own base-colour textures (z-buffered) against the render: luminance correlation 0.67 to 0.80 over 35,000 to 130,000
  pixels for 8 monsters (a wrong UV or texture gives about 0; lighting only scales the colours).
* **Textures.** `--export-textures` wrote 8,227 PNG files (189 MB): every image of the 293 TPL files of `Texture/*.MRG` that decodes and every model's textures; the
  10 members `0xB1-0xBA` of `PICTURE.MRG` are not TPL files (the model-only God entries have no picture) and are skipped. A texture file shows in the viewer as the
  game's picture (a monster card picture was looked at: right colours and orientation); the model textures were looked at in a few exports (`monster_000_tex0.png`).
* The test tools (venv, projection, overlay, texture correlation, contact sheets) are scratch scripts, not committed.
* **Export folder UI (2026-10-15).** Tested through `--test-ui` and `MV_TEST_PICK` (the native dialog was not opened: it cannot be scripted, and the real click is left to the
  user): an export with `--export-dir` (34 files for one monster), an export with no folder where the picker hook answers from another thread (export ran in the picked folder,
  `fk_modelview.ini` written, next run used it without flags), a cancelled picker (nothing exported, message shown), a folder under a file and a folder on a missing drive (both
  refused with the reason), and the two batch buttons from the panel (3 monsters with `--export-ids`; all 8,227 textures, 10 skipped).
* The game port is unaffected: `yugioh_fk.exe` was built from the same tree and its self test passes (0 failures).

Not compared: the viewer against the game's own Team Make Up previews running on PC (the port was not built for this task; the title models `0xB8-0xBA` match the colours and
shapes of a Dolphin title frame), a person looking at the glTF in Blender or another renderer, exports of animations in another renderer (the baked clips were
structure-checked and produced from the same HSD code that draws the viewer's animation).

## The four unused God models

`0xB1-0xB3` and `0xB7` (`docs/new-monsters.md` 1, `docs/game-engine.md` 4.2) are cut-scene models. Screenshots are kept outside the repo, in
`%LOCALAPPDATA%/Temp/ps/reference/unused_content/god_models/` (contact sheets `sheet_unused.png`, `sheet_compare.png`, `sheet_anim.png`, `sheet_b1_obelisk.png`,
`sheet_b2_slifer.png`, `sheet_b3_ra.png`, `sheet_b7.png`).

| Id | What it is | Archive |
|---|---|---|
| `0xB1` | Obelisk the Tormentor: the mesh and textures of the battle Obelisk `0xA1` (and title `0xB8`), one 330-frame animation: it appears (off-screen at frame 0), raises its arms, spreads its wings, crouches, stands | 131 joints, 22 PObjs, 5 lights, camera |
| `0xB2` | Slifer the Sky Dragon: the mesh of `0xA2`, one 200-frame animation: it dives in from the distance, uncoils and spreads its wings | 94 joints, 36 PObjs, 2 lights, fog, camera |
| `0xB3` | The Winged Dragon of Ra: the mesh of `0xA3`, one 120-frame animation: the wings unfold and flap | 135 joints, 13 PObjs, 2 lights, fog, camera |
| `0xB7` | Ra's golden sphere: a different model (28 DObjs, 54 textures, 9 skinned PObjs), one 740-frame animation: the sphere turns and its shell splits open to show feathered wings | 91 joints, 33 PObjs, 2 lights, fog, camera |

The battle Gods and their second forms have four to five animation sets (idle, move, attack...). The three appearance models and the title models `0xB8-0xBA` have one long
animation each. Nothing in the game starts them (`docs/new-monsters.md`); the viewer is the only way to see them.

## Notes for the port (found while building it)

* HSD's camera sets the viewport with `GXSetViewportJitter(left, top, w, h, 0, 1, VIGetNextField())` for the interlaced render mode. With field 0 Aurora's version
  shifts the top by -0.5 and nothing is drawn under the native viewport policy; the viewer's VI shim returns 1. (Whether the game port's own 3D path is affected was not
  investigated; it draws through the same call.)
* The viewer compiles three of the port's files as they are (`gx_chan.c` for the SDK's per-component channel colour semantics, `sdk_os.c`, `sdk_gx.c`) and carries a
  small glue file (`port/modelview/mv_glue.c`) with pass-through versions of the port's GX shims, the inert trace hooks and a VI without retrace.

## Extending it (stage 2 list)

* Animations in glTF beyond bone TRS: shape animations as morph targets, material and texture animations (`KHR_animation_pointer` or a texture-transform clip),
  the archive's camera and light animations as glTF cameras/lights.
* Arenas as scenes: place each scenery piece with its `ModelPlacement` (`scene_def.h`) and export a whole arena or stage as one glTF with the lights and fog.
* A batch "export everything" (monsters, scenes, scenery, textures, pictures) with an index file (names, ids, card numbers, animation lengths).
* Wireframe and normals views; per-scene lighting presets taken from the game's tables; a mask editor for the 256-bit PObj visibility mask the game uses to hide parts.
* Name the animation sets once their uses are catalogued (the cue tables `docs/game-engine.md` 6.4 give the `anim` id of each cue).
* Model importer: **stage 1 done 2026-10-15** (`port/modelview/IMPORT.md`: import onto a donor, the archive writer, the disc patcher `fk_isotool`).
  The exporter could write an image once when several descriptors share texel data (the title Obelisk exports seven identical PNGs).
* A Dear ImGui "texture atlas" mode that shows the UV layout over a model's textures; HD texture packs by texture hash (`port/docs/tool-ideas.md`).
