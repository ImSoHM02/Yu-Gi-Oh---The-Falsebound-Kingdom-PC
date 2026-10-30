# The starter pipeline cache (2026-10-30, lane PIPESEED)

Aurora compiles a render pipeline the first time a draw needs it, on a background thread, and skips every draw that needs it until it is
ready (`pipeline_cache.cpp`, `PipelinePriority::Normal`, "async skip draw"). On a new machine, a new driver or the first run of a graphics
API that is a draw or a whole pass missing for a few frames: the black ground of b000 in the effect gallery (`known-issues.md`, first
entry). Aurora's answer is a starter cache it reads from the program's folder, `initial_pipeline_cache.db`; the port ships one.

## What Aurora does with it

At start (`initialize_pipeline_cache`, inside `aurora_initialize`) Aurora opens the player's `pipeline_cache.db` in its cache folder
(`%APPDATA%/yugioh_fk/` by default, `PORT_CACHE_DIR` for test runs), then:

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

`port/data/pipeline_seed.txt` is the reviewable form: one block per pipeline, the fields of `gx::PipelineConfig` that differ from their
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

`port/tools/pipeline_seed.py` holds the byte layout at the pin and converts both ways (`listing`, `build`, `check`, `count`); the enum
names come from the pinned Aurora's `include/dolphin/gx/GXEnum.h`. The build turns the listing into `initial_pipeline_cache.db` next to
`yugioh_fk.exe` (CMake target `pipeline_seed`, part of the default build and a dependency of `yugioh_fk`, so `pcbuild.py build
yugioh_fk` makes it too); `package.py` ships it (R6) and its content scan runs over it. Writing a listing re-encodes every block and
refuses a database whose blobs do not have the layout's size, so a pin change that moves the layout fails loudly in the tool instead of
producing a seed Aurora would skip.

## Regenerating

```
python port/tools/make_pipeline_seed.py --exe <build>/yugioh_fk.exe --work <scratch>/work/<task>/seed
```

Run it from a build of the branch (the `debug` run reads the debug menu's row and values from the autoplay state line, `dbg=`). Every
run sets `PORT_PIPELINE_SEED=0`, a test hook that points Aurora's resources path at a folder that does not exist, so the build's own
seed is not merged and each cache holds only what that run drew with. Each run gets its own empty cache folder, card and settings,
windowed on the second monitor without taking focus (`SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0`, `SDL_WINDOW_ACTIVATE_WHEN_RAISED=0`) and
muted, three at a time (`--jobs`); then the caches are merged into `port/data/pipeline_seed.txt` in
run order and the tool prints how many pipelines each run added. `--runs` picks runs, `--merge-only` re-merges the caches of an
earlier `--work`. It takes about an hour (59 min on 2026-10-30); review the listing's diff and commit it.

**When:** whenever the Aurora pin changes (`link-bringup.md`, "Aurora pin"; release checklist R8), and when the port changes what it
draws with (a new renderer path, a new GX state the port sets, a patch to Aurora's shader generation such as the GX line expansion of
lane AURLINES).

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

## An Aurora change? (proposal, not done)

None is needed for players: paced, the seed leaves no skipped draw on any API. Two small changes would help the harness and D3D11, for
the Aurora pin's patch step (lane AURLINES) or upstream:

1. **A skipped-draw count in `AuroraStats`.** The gallery and the test runs can then report real skipped draws instead of reading
   the queue length (which includes the warm-up). The measurement build did exactly this with log lines.

   ```diff
   --- a/include/aurora/gfx.h
   +++ b/include/aurora/gfx.h
   @@ typedef struct {
      uint32_t lastStorageSize;
      uint32_t lastTextureUploadSize;
   +  uint32_t skippedDraws; /* since start: draws skipped because their pipeline was still compiling */
    } AuroraStats;
   --- a/lib/gfx/pipeline_cache.cpp
   +++ b/lib/gfx/pipeline_cache.cpp
   @@
    static std::atomic_ref queuedPipelines{detail::resources().stats.queuedPipelines};
    static std::atomic_ref createdPipelines{detail::resources().stats.createdPipelines};
   +static std::atomic_ref skippedDraws{detail::resources().stats.skippedDraws};
   (the same line in the AtomicStatRef branch)
   @@ bool get_pipeline(PipelineRef ref, CompiledPipeline& pipeline) {
      const auto it = g_pipelines.find(ref);
      if (it == g_pipelines.end() || !it->second.main) {
   +    ++skippedDraws;
        return false;
      }
   ```

2. **Block on a pipeline the frame needs during the warm-up** (`PipelinePriority::Blocking` for a draw whose pipeline is still in the
   background queue, behind a config switch): a short stall instead of a skipped draw. Only D3D11 unpaced would gain; not worth a patch
   on these numbers.
