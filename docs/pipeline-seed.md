# The starter pipeline cache (2026-10-30, lane PIPESEED)

Aurora compiles a render pipeline the first time a draw needs it, on a background thread, and skips every draw that needs it until it is
ready (`pipeline_cache.cpp`, `PipelinePriority::Normal`, "async skip draw"). On a new machine, a new driver or the first run of a graphics
API that is a draw or a whole pass missing for a few frames: the black ground of b000 in the effect gallery (`known-issues.md`, first
entry). Aurora's answer is a starter cache it reads from the program's folder, `initial_pipeline_cache.db`; the port ships one.

## What Aurora does with it

At start (`initialize_pipeline_cache`, inside `aurora_initialize`) Aurora opens the player's `pipeline_cache.db` in its cache folder
(`cache/` in the game's folder since 2026-11-18, the per-user folder when the game's folder cannot be written; `--cache-dir` /
`PORT_CACHE_DIR` for test runs; `disc.md` "Where the port's own files go"), then:

1. **Merges the seed** (`seed_pipeline_cache`): opens `<resources path>/initial_pipeline_cache.db` read-only, checks its schema version
   (table `aurora_schema`, value 1; another value: a warning and the file is ignored), and upserts every row into the player's
   `pipeline_cache.db` (`ON CONFLICT(type, hash)`: the row's configuration is replaced, `first_frame_used` keeps the smaller value).
   This happens **at every start**, not once. It logs `Seeded pipeline cache from '<path>' (N rows merged, M rows skipped)`, or
   `No bundled initial pipeline cache found at '<path>'`.
2. **Prunes** rows whose configuration version is older than Aurora's (`prune_old_pipeline_cache_versions`).
3. **Loads** the rows of the current version in `first_frame_used` order and skips any whose blob size is not
   `sizeof(PipelineConfig)` or whose embedded version differs (`load_pipeline_cache_entries`).
4. **Queues every known configuration for a background compile** (`rebuild_pipeline_cache`, `PipelinePriority::Background`), for the
   scene's render target layout and, when it differs, the offscreen one (one colour attachment, no MSAA). A draw that needs a pipeline
   still in that queue moves it to the front queue (`promote_pending_pipeline`), so what the frame needs is compiled next, and its
   draws are skipped until then, as without a seed.

The **resources path** is `AuroraConfig.resourcesPath`; the port leaves it unset, so Aurora takes `SDL_GetBasePath()`, the folder of
`yugioh_fk.exe` (Windows: `GetModuleFileName`), not the current folder. A shortcut, a command line from another folder or a drag onto
the exe all find the seed (checked: the test runs start the exe with another working folder, and the log names
`<scratch>\review\initial_pipeline_cache.db`). Nothing else in Aurora reads the resources path while RmlUi is off.

## What one entry holds

The database has one table (schema 1, Aurora's `PipelineCacheSchema`):

| Column | Content |
|---|---|
| `type` | 1 for a GX pipeline (`ShaderType::GX`), 0 for Aurora's clear pipeline (`ShaderType::Clear`); 2 (RmlUi) is off in the port |
| `hash` | Aurora's `xxh3` of the configuration, seeded with the type; only the row's key (Aurora recomputes it when it loads the row) |
| `config_version` | the configuration's version: 13 for GX (`GXPipelineConfigVersion`), 5 for clear (`ClearPipelineConfigVersion`) |
| `config_size`, `config` | the raw bytes of `gx::PipelineConfig` (2,772 bytes on 64-bit) or `clear::PipelineConfig` (8 bytes) |
| `first_frame_used` | the warm-up order (the seed numbers its rows 0, 1, 2, ... in listing order) |

A `gx::PipelineConfig` (`lib/gx/pipeline.hpp`, `gx.hpp`) is GX pipeline state and nothing else:

* the vertex layout: for each of the 26 GX attributes its type (none, direct, index8/16), component count and type, offset, stride,
  fixed-point shift and byte order, and the vertex stride;
* the TEV: up to 16 stages, each with its colour and alpha inputs (register, texture, rasterised colour, konst selector names, not
  colours), operation, bias, scale, clamp and output register, the texture coordinate, map and colour channel it reads, the swap
  tables, the indirect texture settings;
* the colour channels (material and ambient source, diffuse and attenuation function, lighting on or off; not the light colours or
  positions), the texture coordinate generators (type, source, matrix slot numbers), the indirect stages;
* the alpha compare (two compare functions, their two reference bytes and the logic op), fog type, line or point mode;
* depth function, compare and update, cull mode, blend mode, factors and logic op, colour and alpha update, destination alpha,
  polygon offset.

No texture, vertex, colour value, matrix, light, text or other data from the disc is in it. The configuration is the same on every
graphics API: the per-API compiled shaders live in a separate cache Aurora keeps next to it (`dawn_cache.db`, Dawn's blob cache, keyed by
backend and adapter), which the seed does not touch. So one seed serves D3D12, Vulkan and D3D11, and every first start of an API
recompiles from it.

**What invalidates it:** only the Aurora pin. A new `GXPipelineConfigVersion` (Aurora bumps it when the layout or the meaning of the
configuration changes) makes every row unusable; a layout change without a version bump would make the blob size differ, which Aurora
also refuses. Dawn's version, the driver and the graphics API do not matter. **Stale rows are harmless:** older versions are merged
and pruned again at each start (a few milliseconds), newer versions and wrong sizes are kept in the database but never loaded. The only
cost of a stale seed is that nothing gets warmed. The one case it cannot catch is Aurora changing the meaning of the fields without
bumping the version; regenerating the seed with every pin change covers that too.

## How the repository keeps it

`data/pipeline_seed.txt` is the reviewable form: one block per pipeline, the fields of `gx::PipelineConfig` that differ from their
defaults, enum values by their GX names (prefix dropped), one line per array element:

```
gx 0e063591d44c7b06
  shaderConfig vtxStride=20 tevStageCount=1
  shaderConfig.attrs[9] attrType=DIRECT cnt=3 compType=4 le=0
  shaderConfig.attrs[13] attrType=DIRECT cnt=2 compType=4 offset=12 le=0
  shaderConfig.tevStages[0] colorPass=ZERO,TEXC,RASC,ZERO alphaPass=ZERO,TEXA,RASA,ZERO colorOp.scale=SCALE_2 alphaOp.scale=SCALE_2 kcSel=GX_TEV_KCSEL_2_8 texCoordId=TEXCOORD0 texMapId=TEXMAP0 channelId=COLOR0A0
  shaderConfig.tcgs[0] src=TG_TEX0 mtx=TEXMTX0
  shaderConfig.alphaCompare comp0=GREATER
  config depthFunc=ALWAYS blendMode=BLEND blendFacSrc=SRCALPHA blendFacDst=INVSRCALPHA dstAlpha=4294967295 depthCompare=1 colorUpdate=1
```

`tools/pipeline_seed.py` holds the byte layout at the pin and converts both ways (`listing`, `build`, `check`, `count`); the enum
names come from the pinned Aurora's `decomp/include/dolphin/gx/GXEnum.h`. The build turns the listing into `initial_pipeline_cache.db` next to
`yugioh_fk.exe` (CMake target `pipeline_seed`, part of the default build and a dependency of `yugioh_fk`, so `pcbuild.py build
yugioh_fk` makes it too); `package.py` ships it (R6) and its content scan runs over it. Writing a listing re-encodes every block and
refuses a database whose blobs do not have the layout's size, so a pin change that moves the layout fails loudly in the tool instead of
producing a seed Aurora would skip.

## Regenerating

```
python tools/make_pipeline_seed.py --exe <build>/yugioh_fk.exe --work <scratch>/work/<task>/seed
```

Run it from a build of the branch (the `debug` run reads the debug menu's row and values from the autoplay state line, `dbg=`). Every
run sets `PORT_PIPELINE_SEED=0`, a test hook that points Aurora's resources path at a folder that does not exist, so the build's own
seed is not merged and each cache holds only what that run drew with. Each run gets its own empty cache folder, card and settings,
windowed on the second monitor without taking focus (`SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0`, `SDL_WINDOW_ACTIVATE_WHEN_RAISED=0`) and
muted, three at a time (`--jobs`); then the caches are merged into `data/pipeline_seed.txt` in
run order and the tool prints how many pipelines each run added. `--runs` picks runs, `--merge-only` re-merges the caches of an
earlier `--work`. It takes about an hour (59 min on 2026-10-30); review the listing's diff and commit it.

**When:** whenever the Aurora pin changes (`link-bringup.md`, "Aurora pin"; release checklist R8), and when the port changes what it
draws with (a new renderer path, a new GX state the port sets, a patch to Aurora's shader generation such as the GX line expansion of
lane AURLINES). Not needed for patches 0004 and 0005 (lane HEAVYPROPS): they change buffer sizes and when a frame is handed over, not a
pipeline configuration, a shader or a bind group layout, so every row stays valid (checked: the seed merges 749 rows with none skipped,
and a cold duel and map compile nothing outside it).

## Coverage (2026-10-30)

The generator's run of 2026-10-30 (D3D12, three runs at a time):

| Run | What it plays | Pipelines | New | Union | Time |
|---|---|---|---|---|---|
| boot | opening movie, title, two battle demos (12,000 frames, unpaced) | 86 | 86 | 86 | 70 s |
| gallery | all 233 effect modules in the battle demo, targets `100,1`, seed 5 | 360 | 295 | 381 | 23 min |
| gallery2 | the same aimed the other way (`1,100`), seed 11 | 343 | 32 | 413 | 23 min |
| debug | debug menu PREVIEW of arenas 0-18 with both armies at times 0-3, TEAM-EDIT, CHALLENGE | 274 | 79 | 492 | 66 s |
| yugi | Yugi's story from NEW GAME to the ending (21 missions won, Y15 with the assist) | 537 | 206 | 698 | 57 min |
| seto | Seto's story (20 won) | 509 | 20 | 718 | 46 min |
| joey | Joey's story through the mission select (9 won) | 390 | 31 | 749 | 22 min |

749 pipelines: 748 GX and Aurora's one clear pipeline; `pipeline_seed.txt` is 765 KB, `initial_pipeline_cache.db` 3.1 MB. The new
pipelines of the later runs are real material differences (TEV inputs, konst selectors, texture coordinates, vertex layouts; compared
field by field with the nearest earlier configuration), not varying numbers such as alpha references, so the set is finite.

**Saturation:** a second, independent set of the same kinds of runs earlier that day (the same galleries and debug menu, Yugi's story
in three parts, Seto's whole story, Joey's first two missions, plus every cut-scene of the debug menu's EVENT row and five
`--start-mission` maps) has **no** pipeline outside the 749. After Yugi's story, Seto's whole story adds 20 and Joey's 31. What can
still be missing: a mission, effect variant or menu no run reached (Joey's three missions the scripted player lost, the creation
arguments other than 0, mods' new content).

Left out of the generator (0 new pipelines): the EVENT row (event 2 waits for an input the menu run does not give), the start-mission
maps. The debug menu's arena 19 hangs on the way into PREVIEW (`known-issues.md`, 2026-10-30), so the run stops at 18.

## Measured on a cold cache (2026-10-30)

AMD Radeon RX 6700 XT, Windows 10. "Cold" is an empty `PORT_CACHE_DIR` (no `pipeline_cache.db`, no `dawn_cache.db`); the GPU driver's
own shader cache outside the game was not cleared, so a really new machine compiles slower than this (on Vulkan the second and third
no-seed runs had a third of the first one's skipped draws). Skipped draws were counted with a measurement build whose Aurora logs
every failed pipeline lookup and the queue length (`build/cw/worker_tools/pipeseed/aurora_measure.patch` of the main checkout,
applied to a copy of the pinned Aurora and built with `pcbuild.py --aurora <copy>`; never shipped; see the proposal below for a
shippable form). The scripts are next to it (`measure.sh`, `skips.py`, `pace.py`, `startup.sh`). With the seed off = `PORT_PIPELINE_SEED=0`.

**A player's first start** (paced at 30 fps: opening, title, the battle demo; 4,000 frames, 134 s):

| API | Skipped draws, no seed | With the seed | Warm-up (all 749 compiled) |
|---|---|---|---|
| D3D12 (default) | 4,364 in 106 frames | **0** | 47.7 s |
| Vulkan | 3,257 in 82 frames (reruns 1,182 and 1,141) | **0** (3 runs) | 25.3 s (reruns 8.0 and 8.4 s) |
| D3D11 | 40,711 in 284 frames | **0** (2 runs) | 126.9 s |

Warming does not skip draws itself: the title's and the demo's pipelines are first in the listing, and a pipeline a frame needs moves
to the front of the queue. Frame pacing during the warm-up stayed at 33.3-33.4 ms per frame on every API (two early Vulkan runs with
slow windows had them after the warm-up had finished, while another lane's game and Dolphin ran; a third pair on a quiet machine was
33.4 ms with and without).

**b000 and b011, paced** (the gallery inside the demo, D3D12): no compiling frame in either module with or without the seed (as
EFXBUG found); the 4,561 draws the run skipped without the seed were all in the title and the demo's start.

**Unpaced (the gallery, autoplay):** the harness case that showed the black ground.

| Modules | API | Skipped draws, no seed | With the seed |
|---|---|---|---|
| b000, b011 | D3D12 | 265,541 in 773 frames (b000: 180 compiling frames) | **0** |
| b000, b011 | Vulkan | 3,396 in 98 frames | **0** |
| b000, b011 | D3D11 | 477,450 in 1,689 frames | 217,997 in 1,018 frames |
| b136, z168, z310 (late in the listing) | D3D12 | 160,084 in 864 frames | 21 in 21 frames |
| b136, z168, z310 | Vulkan | 3,922 in 108 frames | **0** |
| b136, z168, z310 | D3D11 | 382,351 in 1,498 frames | 175,588 in 1,015 frames |

**The whole gallery, unpaced, D3D12, cold cache, with the seed** (all 233 modules, targets `100,1`, seed 5; the first module waited
for the warm-up, 49 s): 27 skipped draws in 19 frames over the 15-minute run, no module with a compiling frame; 6 pipelines were not in
the seed and were compiled on first use. Without the seed the same kind of run (the generator's, cold) had compiling frames in 18 to 23
modules, 819 such frames in all.

On D3D11 one pipeline compile takes about 170 ms (FXC), so unpaced runs reach the modules long before the 127 s warm-up is through and
each pipeline still missing costs the frames of its own compile. A player on D3D11 (Aurora's last fallback) can still see a draw or two
missing in the first two minutes of the first start; after that, and on every later start, nothing.

**Start-up:** the process time of a 30-frame run (three of each): D3D12 2.6-5.8 s cold with or without (noise), warm +0.03 to +0.1 s;
Vulkan cold +0.24 to +0.44 s, warm +0.04 to +0.21 s; D3D11 cold -0.2 to +0.5 s, warm +0.1 to +0.3 s. The merge of 749 rows at each start
is part of the warm number. A second start with a warm cache has all 749 pipelines ready 0.35 s after start (D3D12, Dawn's cache).

The gallery waits for Aurora's queue to empty before its first module (`PORT_FX_GALLERY_WARM=0` turns that off, for the frame-exact
console comparison), because its "pipelines were compiling" count reads Aurora's queue length, which includes the warm-up.

## The toolkit

`fk_toolkit.exe` sits in the same build folder and starts Aurora the same way (`tk_main.cpp`: no resources path, so the exe's
folder), so it merges the same seed into its own cache (`%APPDATA%/fk_toolkit/`, no cache-folder option) and compiles the 749 game
pipelines in the background at its first start on a machine (about 50 s on D3D12, its own draws first), then from Dawn's cache in a
fraction of a second. It does not matter much: the model and stage views draw the game's models through the same GX state, so the
seed is more likely to help them than hurt, and the release folder does not contain the toolkit (R6). Not run here, because a run
would write into the owner's own toolkit cache. If the toolkit should not take it, the toolkit sets `config.resourcesPath` to a folder
of its own (a toolkit repository change).

## Aurora changes

None is needed for players: paced, the seed leaves no skipped draw on any API. Two small changes help the harness and D3D11:

1. **A skipped-draw count in `AuroraStats`: done** (2026-10-31, lane SHADERMSG) as Aurora patch 0003
   (`cmake/aurora-patches/0003-pipeline-progress-stats.patch`, `link-bringup.md` "Aurora pin"), together with a count of finished
   pipelines: `AuroraStats.skippedDraws` and `AuroraStats.finishedPipelines`, both since start. `PORT_FRAME_TIMES` writes them as
   columns 6 and 7 (`finished_pipelines skipped_draws`; since lane HEAVYPROPS the per-frame buffer bytes and draw calls follow), the Developer tab shows the skipped draws, and the shader message below
   uses both. The measurement build's log lines are no longer needed to count skipped draws.

2. **Wait for the pipelines a frame needs: done** (2026-11-01, lane HEAVYPROPS) as Aurora patch 0005, in another form than first
   proposed: not a blocking lookup per draw but a wait, before each render pass is handed over for drawing, for every pipeline the
   draws asked for, within a time per frame ("Waiting for a frame's pipelines" below). The numbers above were the title and the demo;
   a duel or a map reached during the warm-up does skip draws, paced too.

## The shader message (2026-10-31, lane SHADERMSG)

Owner request of 2026-10-31: a message while shaders compile, with progress. While Aurora compiles pipelines for longer than half a
second, a small line in the bottom right corner of the window says **"Preparing shaders 312 / 749"** with a thin progress bar beside
it in the menu's accent colour, over a dark rounded box, in the settings menu's font. It is drawn with ImGui on top of the finished
picture (`port_menu.cpp`, `draw_shader_message`, after the fast-forward indicator and before the toasts), sized by the menu's scale
(the window's height), so it sits at the same place relative to the game at any resolution. It anchors to the window's corner: in
widescreen that is the picture's corner; at 4:3 in a wider window it sits in the black bar. It steps aside for the Developer tab's
screenshots like the toasts.

**The numbers** come from Aurora patch 0003 ("Aurora changes" above). A burst starts when Aurora's queue stops being empty;
`done = finishedPipelines - finishedPipelines when the queue was last empty`, `total = done + queuedPipelines`. At start that is the
seed's warm-up (749 on a first start), later the few pipelines a new scene or effect needs. The total counts compile jobs (one per
configuration and render target layout; the port's offscreen layout equals the scene's, so 749 at start).

**When it shows** (`port_shadermsg.c`): once a burst has lasted 0.5 s and either a draw was skipped in it (the player is missing
something) or, for a background warm-up that skips nothing, more than 2 s are left at the rate so far. After the queue empties it
shows the full count for 0.8 s, then fades out over 0.4 s; a burst that starts again in that time continues the same count. A log
line marks each appearance and disappearance (`[port] shader message: shown after 0.5 s of compiling, 22 / 749 pipelines, 0 draws
skipped so far`, `... gone, 749 pipelines in 49.5 s ..., 0 draws skipped`).

**Where:** the bottom right corner, one low line. Checked in in-app screenshots (`--shot`, `PORT_SHADER_MSG=demo`) over the title,
the world map, mission 1's map HUD and its four battles at 1600x900 widescreen and 1280x960 4:3 (`<scratch>/review/files/shadermsg/`,
game content, not in the repository): the map's minimap (top left), time limit (top right) and CURSOR / CAMERA plates (bottom left
and centre) are clear of it; the battle has status plates in all four corners and the attack names above the bottom ones, all ending
at about 95% of the window's height, so the message is one line low enough to stay below them (a first two-line box touched the
bottom right plate). Every corner had something; the bottom right one has the most room.

**Setting:** `graphics.shader_message` (Settings > Graphics > Rendering, "Show shader preparation", on by default; in "Reset graphics
to defaults"). Off in scripted runs whatever the setting says (`--selftest`, `--frames`, `--seconds`, `--input-script`, `--autoplay`,
`--shot`, `PORT_NO_DIALOG=1`, the effect gallery's `PORT_FX_GALLERY`, so also `make_pipeline_seed.py` and `story_run.py`), so their
screenshots do not change. `PORT_SHADER_MSG=1` shows it there too (with the setting on), `0` never, `demo` always with a fixed
"312 / 749" (for placement screenshots).

**Measured** (AMD Radeon RX 6700 XT, Windows 10, paced, empty `PORT_CACHE_DIR`, `PORT_SHADER_MSG=1`; scripts in the main checkout's
`build/cw/worker_tools/shadermsg/`):

| API | First start with the seed | Warm restart | No seed (`PORT_PIPELINE_SEED=0`) |
|---|---|---|---|
| D3D12 | shown at 0.5 s (22 / 749), 749 / 749 at 49.5 s (41.6 s in a second run), gone 1.2 s later; 0 draws skipped | queue empty at 0.3 s: not shown | shown once at the title, 36 pipelines in 4.0 s (2,148 skipped draws in that burst); 4,170 in the 80 s run, the rest in bursts under 0.5 s |
| Vulkan | shown at 0.5 s (23 / 749), 749 at 28.4 s; 0 skipped | 2.4-3.9 s to empty but about 240 done at 0.5 s: not shown (it was, for 3.4 s, with a first 0.3 s rule; hence 2 s) | never shown: 1,535 skipped draws, every burst under 0.5 s |
| D3D11 | shown at 0.5 s (11 / 749), 749 at 117.7 s; 0 skipped | queue empty at 0.17 s: not shown | shown twice: 8 pipelines in 2.2 s (1,701 skipped), 39 in 7.4 s (17,153 skipped); 18,957 in the 150 s run |

**Cost:** the frame's work time (`PORT_FRAME_TIMES`, frames 300-900 of the title, warm cache) with the message always shown
(`demo`) against never: D3D12 6.84 / 6.91 ms against 6.82 / 6.92 (two more pairs 7.70 / 7.95 against 7.53 / 7.06: run-to-run noise
of the same size both ways), Vulkan 5.51 / 5.50 against 5.48 / 5.47, D3D11 5.46 / 5.48 against 5.50 / 5.42. Hidden it reads three
counters and returns.

**Self test:** 13 checks (`port_selftest_shadermsg`): made-up counter sequences for a warm D3D12 cache, a warm Vulkan start, a slow
warm-up (shows at 0.5 s with its own count, reaches 749 / 749, gone 1.2 s after the queue empties), short bursts with and without
skipped draws, the setting off, the setting's definition, and Aurora's counters.

**Not verified:** a real high-DPI display, a player's machine with a slower disk (the warm Vulkan start is the closest case: a warm
restart that keeps a steady rate for more than about 2.5 s would show it), the fade on screen (its timing is in the self test), Linux.

## Waiting for a frame's pipelines (2026-11-01, lane HEAVYPROPS)

**What was seen.** Twice a first run with an empty cache drew things missing for a moment: the camp's fort and Team Make Up's HP bars
(the map test lane), and a duel's first command-menu frame with a black floor and the player's monster missing (the props lane). Both
reached a scene within seconds of a cold start, while the seed's warm-up still ran (749 pipelines, about 47 s on D3D12). A draw whose
pipeline is still in the warm-up's queue moves it to the front queue (`promote_pending_pipeline`) but is skipped until the worker has
compiled it. Measured paced (30 frames a second, `PORT_TURBO=0` through the harness), D3D12, cold, the debug menu's BATTLE in arena 1
7 s after start: **665 draws skipped in 45 frames**: 16 to 22 in each of the duel's first 40 frames, 43 in each of the four frames the
command menu opens, 30 and 7 later. y04's map from `--start-mission`: 60 draws in six frames as Team Make Up opens. The skipped draws were
all pipelines of the seed (749 finished, 749 created: nothing outside it).

**Why a wait at the end of the frame was not enough.** A frame with copies (the battle's EFB copies) hands several render passes to the
render thread, each encoded as soon as it ends (`enqueue_pass`); a first try that waited in `aurora_end_frame` left the skips as they
were (a diagnostic build showed the skipped pipelines still in the front queue when their pass was encoded).

**The fix: Aurora patch 0005** (`cmake/aurora-patches/0005-gfx-frame-pipeline-wait.patch`). `aurora_set_pipeline_wait(ms)`:
before a render pass is handed over, `wait_for_frame_pipelines` waits until the front queue is empty and the worker is not compiling
one of its pipelines, within `ms` per frame in all. The warm-up's own background compiles are not waited for. The port sets 500 ms
(`port_pipeline_wait_configure` after `aurora_initialize`; `PORT_PIPELINE_WAIT_MS` overrides it, 0 turns it off). With it, the same runs:

| Run (paced, cold, D3D12) | Skipped draws | Long frames |
|---|---|---|
| duel, no wait | 665 in 45 frames | none over 40 ms past the load |
| duel, 500 ms | 11 in the first 2 frames (the first frame needs more than 500 ms of compiles) | 533 ms (the first duel frame, behind the fade), 270, 62, 264, 150 (the command menu opening), 204 ms |
| duel, 5000 ms, waiting at the end of the frame only (first try) | 103 in 5 frames | 886 ms, then 45, 230, 185 and 158 ms |
| map, no wait | 60 in 6 frames | none |
| map, 500 ms | **0** | one 125 ms frame (Team Make Up opening) |

So during the warm-up's first minute a player sees a short pause where pieces were missing; after the warm-up, and on every later
start, nothing waits (ordinary duel and map runs with a warm cache: the same frames and screenshots as before the patch). A pipeline that
is not in the seed (compiled on first use) also makes its frame wait, up to the compile time, instead of losing its draws for a few
frames. Not measured: D3D11 and Vulkan (on D3D11 a compile takes about 170 ms, so a frame can wait for about three), and a machine whose
first start takes longer to reach a scene.

**With frame generation (lane FLASH144, 2026-11-03).** The runs above were paced at 30 frames a second. Above 30, a frame that waits
here is one present of frame generation, and before 2026-11-03 one such present (longer than a tick) stopped frame generation from
presenting at all: its cost estimate stayed above a tick (frame-rate.md, "Pacing", the two limits; fixed). Two programs started at
once on one cold cache (an online versus on one PC, 144 fps, MSAA 8x, 4x): 21 and 10 draws skipped in each one's first two battle
ticks, inside the battle's black fade; with a copy of the owner's warm caches none.
