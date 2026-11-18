# The starter pipeline cache

Aurora compiles a render pipeline the first time a draw needs it, on a background thread, and skips every draw that needs it until it is
ready (`pipeline_cache.cpp`, `PipelinePriority::Normal`, "async skip draw"). On a new machine, a new driver or the first run of a graphics
API that is a draw or a whole pass missing for a few frames: the black ground of b000 in the effect gallery (`known-issues.md`, "Draws
missing while new pipelines compile on a cold shader cache"). Aurora's answer is a starter cache it reads from the program's folder, `initial_pipeline_cache.db`; the port ships one.

## What Aurora does with it

At start (`initialize_pipeline_cache`, inside `aurora_initialize`) Aurora opens the player's `pipeline_cache.db` in its cache folder
(`cache/` in the game's folder, the per-user folder when the game's folder cannot be written; `--cache-dir` /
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
the exe all find the seed. Nothing else in Aurora reads the resources path while RmlUi is off.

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
yugioh_fk` makes it too); `package.py` ships it and its content scan runs over it. Writing a listing re-encodes every block and
refuses a database whose blobs do not have the layout's size, so a pin change that moves the layout fails loudly in the tool instead of
producing a seed Aurora would skip.

## Regenerating

```
python tools/make_pipeline_seed.py --exe <build>/yugioh_fk.exe --work <work dir>/seed
```

Run it from a build of the branch (the `debug` run reads the debug menu's row and values from the autoplay state line, `dbg=`). Every
run sets `PORT_PIPELINE_SEED=0`, a test hook that points Aurora's resources path at a folder that does not exist, so the build's own
seed is not merged and each cache holds only what that run drew with. Each run gets its own empty cache folder, card and settings,
windowed on the second monitor without taking focus (`SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0`, `SDL_WINDOW_ACTIVATE_WHEN_RAISED=0`) and
muted, three at a time (`--jobs`); then the caches are merged into `data/pipeline_seed.txt` in run order and the tool prints how
many pipelines each run added. `--runs` picks runs, `--merge-only` re-merges the caches of an earlier `--work`. It takes about an
hour; review the listing's diff and commit it.

**When:** whenever the Aurora pin changes (`link-bringup.md`, "Aurora pin"; release checklist R8), and when the port changes what it
draws with (a new renderer path, a new GX state the port sets, a patch to Aurora's shader generation such as the GX line expansion
of patch 0001). Patches that change only buffer sizes or when a frame is handed over (0004, 0005) leave every row valid.

## Coverage

The generator's runs:

| Run | What it plays |
|---|---|
| boot | opening movie, title, two battle demos (12,000 frames, unpaced) |
| gallery | all 233 effect modules in the battle demo, targets `100,1`, seed 5 |
| gallery2 | the same aimed the other way (`1,100`), seed 11 |
| debug | debug menu PREVIEW of arenas 0-18 with both armies at times 0-3, TEAM-EDIT, CHALLENGE |
| yugi | Yugi's story from NEW GAME to the ending |
| seto | Seto's story |
| joey | Joey's story through the mission select |

They give 749 pipelines (748 GX and Aurora's one clear pipeline; `pipeline_seed.txt` about 765 KB, `initial_pipeline_cache.db`
about 3 MB). The pipelines the later runs add are real material differences (TEV inputs, konst selectors, texture coordinates,
vertex layouts), not varying numbers such as alpha references, so the set is finite: an independent set of the same kinds of runs
(plus every cut-scene of the debug menu's EVENT row and five `--start-mission` maps) found no pipeline outside it. What can still be
missing: a mission, effect variant or menu no run reached (missions the scripted player lost, effect creation arguments other than
0, mods' new content). The debug menu's arena 19 hangs on the way into PREVIEW (`known-issues.md`), so the debug run stops at 18.

## What the seed does

With the seed a player's first start (paced: opening, title, battle demo) skips no draw on D3D12, Vulkan or D3D11; without it
the title and the demo lose thousands of draws over their first frames. Warming does not skip draws itself: the title's and the
demo's pipelines are first in the listing, and a pipeline a frame needs moves to the front of the queue. The warm-up of all 749
takes tens of seconds on D3D12 and Vulkan and about two minutes on D3D11 (one compile takes about 170 ms there, FXC), so a player on
D3D11 (Aurora's last fallback) can still see a draw or two missing in the first two minutes of the first start; after that, and on
every later start, nothing. The merge at each start costs a fraction of a second; a second start with a warm cache has all
pipelines ready within half a second (Dawn's cache).

The effect gallery waits for Aurora's queue to empty before its first module (`PORT_FX_GALLERY_WARM=0` turns that off, for the
frame-exact console comparison), because its "pipelines were compiling" count reads Aurora's queue length, which includes the
warm-up.

## The toolkit

`fk_toolkit.exe` sits in the same build folder and starts Aurora the same way (`tk_main.cpp`: no resources path, so the exe's
folder), so it merges the same seed into its own cache (its user folder, `--user-dir`; `PORT_CACHE_DIR` first) and compiles the
game pipelines in the background at its first start on a machine, then takes them from Dawn's cache. The model and stage views draw
the game's models through the same GX state, so the seed helps them too. If the toolkit should not take it, it sets
`config.resourcesPath` to a folder of its own.

## Aurora changes

Two Aurora patches serve the seed and the pipelines (`link-bringup.md` "Aurora pin"):

1. **Patch 0003** (`cmake/aurora-patches/0003-pipeline-progress-stats.patch`): `AuroraStats.skippedDraws` and
   `AuroraStats.finishedPipelines`, both since start. `PORT_FRAME_TIMES` writes them as columns 6 and 7 (`finished_pipelines
   skipped_draws`; the per-frame buffer bytes and draw calls follow), the Developer tab shows the skipped draws, and the shader
   message below uses both.
2. **Patch 0005**: a wait for the pipelines a frame needs ("Waiting for a frame's pipelines" below).

## The shader message

While Aurora compiles pipelines for longer than half a second, a small line in the bottom right corner of the window says
**"Preparing shaders 312 / 749"** with a thin progress bar beside it in the menu's accent colour, over a dark rounded box, in the
settings menu's font. It is drawn with ImGui on top of the finished picture (`port_menu.cpp`, `draw_shader_message`, after the
fast-forward indicator and before the toasts), sized by the menu's scale (the window's height), so it sits at the same place
relative to the game at any resolution. It anchors to the window's corner: in widescreen that is the picture's corner; at 4:3 in a
wider window it sits in the black bar. It steps aside for the Developer tab's screenshots like the toasts.

**The numbers** come from Aurora patch 0003. A burst starts when Aurora's queue stops being empty;
`done = finishedPipelines - finishedPipelines when the queue was last empty`, `total = done + queuedPipelines`. At start that is the
seed's warm-up (749 on a first start), later the few pipelines a new scene or effect needs. The total counts compile jobs (one per
configuration and render target layout; the port's offscreen layout equals the scene's, so 749 at start).

**When it shows** (`port_shadermsg.c`): once a burst has lasted 0.5 s and either a draw was skipped in it (the player is missing
something) or, for a background warm-up that skips nothing, more than 2 s are left at the rate so far (a warm Vulkan start empties
its queue in a few seconds at a high rate and should not flash the message). After the queue empties it shows the full count for
0.8 s, then fades out over 0.4 s; a burst that starts again in that time continues the same count. A log line marks each appearance
and disappearance (`[port] shader message: shown after 0.5 s of compiling, 22 / 749 pipelines, 0 draws skipped so far`,
`... gone, 749 pipelines in 49.5 s ..., 0 draws skipped`).

**Where:** the bottom right corner, one low line. Over the title, the world map, the map HUD and battles at widescreen and 4:3 it
clears the map's minimap (top left), time limit (top right) and CURSOR / CAMERA plates (bottom left and centre); the battle has
status plates in all four corners and the attack names above the bottom ones, all ending at about 95% of the window's height, so
the message is one line, low enough to stay below them. The bottom right corner has the most room.

**Setting:** `graphics.shader_message` (Settings > Graphics > Rendering, "Show shader preparation", on by default; in "Reset graphics
to defaults"). Off in scripted runs whatever the setting says (`--selftest`, `--frames`, `--seconds`, `--input-script`, `--autoplay`,
`--shot`, `PORT_NO_DIALOG=1`, the effect gallery's `PORT_FX_GALLERY`, so also `make_pipeline_seed.py` and `story_run.py`), so their
screenshots do not change. `PORT_SHADER_MSG=1` shows it there too (with the setting on), `0` never, `demo` always with a fixed
"312 / 749" (for placement screenshots). Hidden, it reads three counters and returns.

**Self test** (`port_selftest_shadermsg`): made-up counter sequences for a warm D3D12 cache, a warm Vulkan start, a slow warm-up
(shows at 0.5 s with its own count, reaches 749 / 749, gone 1.2 s after the queue empties), short bursts with and without skipped
draws, the setting off, the setting's definition, and Aurora's counters.

**Not verified:** a real high-DPI display, a player's machine with a slower disk (a warm restart that keeps a steady rate for more
than about 2.5 s would show it), the fade on screen (its timing is in the self test), Linux.

## Waiting for a frame's pipelines

**The problem.** A scene reached within seconds of a cold start, while the seed's warm-up still runs, draws things missing for a
moment (a duel's first command-menu frame with a black floor and the player's monster missing; the camp's fort and Team Make Up's HP
bars on a map). A draw whose pipeline is still in the warm-up's queue moves it to the front queue (`promote_pending_pipeline`) but
is skipped until the worker has compiled it: a duel entered 7 s after a cold start skipped hundreds of draws over its first 45
frames, all of them pipelines of the seed. A wait at the end of the frame is not enough: a frame with copies (the battle's EFB
copies) hands several render passes to the render thread, each encoded as soon as it ends (`enqueue_pass`).

**The fix: Aurora patch 0005** (`cmake/aurora-patches/0005-gfx-frame-pipeline-wait.patch`). `aurora_set_pipeline_wait(ms)`:
before a render pass is handed over, `wait_for_frame_pipelines` waits until the front queue is empty and the worker is not compiling
one of its pipelines, within `ms` per frame in all. The warm-up's own background compiles are not waited for. The port sets 500 ms
(`port_pipeline_wait_configure` after `aurora_initialize`; `PORT_PIPELINE_WAIT_MS` overrides it, 0 turns it off).

So during the warm-up's first minute a player sees a short pause (a few frames of 100-500 ms) where pieces were missing; a duel's
very first frame can need more than 500 ms of compiles and still skip a few draws behind the fade. After the warm-up, and on every
later start, nothing waits. A pipeline that is not in the seed (compiled on first use) also makes its frame wait, up to the compile
time, instead of losing its draws for a few frames. Not measured: D3D11 and Vulkan (on D3D11 a frame can wait for about three
compiles), and a machine whose first start takes longer to reach a scene.

**With frame generation** a frame that waits here is one present of frame generation; its cost estimate copes with a present
longer than a tick (frame-rate.md, "Pacing", the two limits). Two programs started at once on one cold cache (an online versus on
one PC) skip a few draws in each one's first two battle ticks, inside the battle's black fade.
