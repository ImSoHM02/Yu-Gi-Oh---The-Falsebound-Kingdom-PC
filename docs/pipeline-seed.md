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

Run it from a build of the branch (the `debug` run needs the autoplay's debug menu line) with **no** `initial_pipeline_cache.db` next
to the exe (it refuses otherwise: a seeded run would record the seed back). It starts each run with its own empty cache folder, card
and settings, windowed on the second monitor and muted, three at a time (`--jobs`), then merges the caches into
`port/data/pipeline_seed.txt` in run order and prints how many pipelines each run added. `--runs` picks runs, `--merge-only` re-merges
the caches of an earlier `--work`. Review the listing's diff and commit it.

**When:** whenever the Aurora pin changes (`link-bringup.md`, "Aurora pin"; release checklist R8), and when the port changes what it
draws with (a new renderer path, a new GX state the port sets, a patch to Aurora's shader generation such as the GX line expansion).

## Coverage

MEASUREMENTS

## Measured on a cold cache

MEASUREMENTS2

## The toolkit

`fk_toolkit.exe` sits in the same build folder and starts Aurora the same way (`tk_main.cpp`, `config.appName = "fk_toolkit"`, no
resources path), so it merges the same seed into its own cache (`%APPDATA%/fk_toolkit/`) and warms the game's pipelines in the
background at every start. TOOLKIT

## Not done

* An Aurora option to block on the pipelines a frame needs (a stall instead of a skipped draw). PROPOSAL
