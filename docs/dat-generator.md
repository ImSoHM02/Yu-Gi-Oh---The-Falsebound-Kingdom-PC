# Archive type descriptors: the generator

Step 1 of section 9 of `spike-report.md`. The PC build loads every GameCube archive (HSD model
archives, the game's own `scene_data`, Nintendo TPL files) by rebuilding its structs in host layout
from **type descriptors** (`src/dat_convert.{h,c}`): scalars are byte-swapped once, pointers become
host pointers, GPU data (textures, display lists, vertex arrays, palettes, keyframe streams) stays
big-endian where it is. The descriptors are no longer written by hand: `tools/gen_dat_types.py`
generates them from the decomp headers.

## Running it

From a plain shell, with the Aurora checkout (the same one the build uses):

    python tools/gen_dat_types.py --aurora <aurora checkout> --out-dir <dir> --listing <dir>/listing.txt

It writes `dat_types_gen.c` and `dat_types_gen.h` (plus the readable listing, which is the quickest way
to review what a header change did). The MSVC environment is captured with `vcenv.py` unless the shell
already has `INCLUDE` set; clang is Visual Studio's (`--clang` to override). On Linux (`linux.md`) no MSVC environment is used:
the host layout is `x86_64-pc-linux-gnu` and the GameCube layout `i686-pc-linux-gnu -malign-double` (same output as Windows, 2026-10-30).

The CMake build does this itself: `port_dat` depends on a custom command that regenerates the files
into `<build dir>/dat_gen/` when `tools/gen_dat_types.py`, `tools/dat_types.toml` or any header under
`decomp/include/` or `decomp/src/` changes. Nothing generated is checked in: the tables are a function of the
annotations, a checked-in copy could only go stale or be edited by hand, and a failed generation stops
the build with a message naming the field at fault. (To review a generated file in a diff instead, point
`--out-dir` at a source directory; nothing else changes.)

    python tools/test_gen_dat_types.py      # 14 tests, a few seconds

`tools/dat_types.toml` is the whole input: the headers to include and the root types (`SceneData`, which has all
four roots of a model archive since 2026-10-08, and `TplPalette`). Every type reachable from a root through pointers
gets a descriptor (56 types today; `model-archives.md` lists the ones in the game's headers). `[functions]` maps functions that annotations call (`GXGetTexBufferSize`) to host
versions (`dat_GXGetTexBufferSize` in `src/dat_helpers.c`).

## How it works

1. **Declarations and annotations** come from clang's text AST dump of a translation unit that includes
   the headers, compiled for `x86_64-pc-windows-msvc` with `-DDAT_ANNOTATIONS` (then `decomp/include/dat_macros.h`
   turns the `DAT_*` macros into `btf_decl_tag` attributes, and the dump prints their text). The dump
   is parsed in Python; the type strings clang prints (`f32 (*)[5]`, `struct (unnamed struct at ...)`)
   by a small parser (`parse_type`). The JSON dump was tried first and does not carry attribute
   arguments.
2. **GameCube layout** (field offsets, struct sizes) comes from the same headers compiled for
   `i686-pc-windows-msvc`: a probe translation unit of `enum { DATP_n = __builtin_offsetof(T, a.b), ... }`
   whose values the AST dump prints. clang's i686 layout equals the PowerPC EABI layout for these
   types (the spike's `dat_selfcheck` showed it for the 43 hand-written ones; it passes again for all
   generated ones on an x86 build, where file offset must equal `offsetof`). Only 1, 2 and 4 byte
   scalars are accepted (an 8-byte one is an error) and bit-fields are refused (MWCC and clang allocate
   bits in opposite order: describe such a struct by hand). `-enum int` makes enums 4 bytes, as clang.
3. **Host layout** is not computed: the generated C says `offsetof(struct X, path)` and `sizeof(struct X)`
   and the host compiler fills them in, so the same file serves the 64-bit build and the 32-bit in-place
   fallback.
4. Nested structs and arrays are flattened into leaf fields with their member paths; neighbouring
   scalars of one kind that are contiguous in both layouts become one run (`rotation.x..position.z: F32 x9`).

## The annotation vocabulary

The headers carry the annotations of the Melee project's `dat_macros.h`. The generator reads these
(`DAT_COUNT`, `DAT_TERMINATED`, `DAT_EXTENT`, `DAT_IF`, `DAT_BLOB`, `DAT_TYPE`); `DAT_BIND`, `DAT_SCRIPT`
and `DAT_ROOTS` are not supported (an error if one appears on a described field). Four macros were
added for the port (documented in `decomp/include/dat_macros.h`; they expand to nothing in the console build):

| Macro | Meaning |
|---|---|
| `DAT_ID` | pointer is an opaque key (`HSD_IDInsertToTable` / `HSD_IDGetData`), not something to follow as the declared type; the loader maps it to whatever it converted at that offset |
| `DAT_UNTYPED` | relocated pointer whose target is not described; reported as an unexplained pointer |
| `DAT_COMMON` | on a union member: the shared prefix, valid whichever member is live; conditions of the other members read from it |
| `DAT_TERMINATED_AT(member, value)` | like `DAT_TERMINATED`, for an element whose terminator is not its first word (`HSD_RvalueList`: `joint == NULL`) |

`DAT_BLOB` is also accepted on a pointer member (the Melee macro is documented for a `u8` typedef): `u16* lut DAT_BLOB DAT_COUNT(n_entries)` is a palette the GPU reads as stored.

**Pointer classification** (`classify_ptr`), first match wins:

| Declaration | Descriptor |
|---|---|
| `DAT_ID` / `DAT_UNTYPED`, function pointer, bare `void*` | id / untyped |
| `DAT_BLOB` on the field or on the pointee typedef, `u8*`/`s8*`, `void*` with `DAT_COUNT` or `DAT_EXTENT` | blob (`DAT_COUNT` elements of the pointee's width; `DAT_EXTENT`: the length is "up to what follows", recorded for `dat_blob_extent`) |
| `char*` | NUL-terminated string, left in place |
| `T**` | NULL-terminated array of pointers (`DAT_COUNT` counts the pointers); if the pointee is a typedef carrying `DAT_TERMINATED`, each element is a terminated array (`HSD_EnvelopeList`) |
| `T*` with `DAT_COUNT`, `DAT_TERMINATED(_AT)` or `DAT_EXTENT` | array of `T` (struct, or scalar / array of scalars: `f32 (*)[4]` with `DAT_COUNT(3)` is a `Mtx`) |
| `T*` | one `T` |

**Unions**: members are tested in declaration order and the first live one wins, so each member's
condition is its own `DAT_IF` and the negation of the earlier ones. `DAT_IF(false)` members are layout
aliases and add nothing. A member without `DAT_IF` always matches, so a member after it is an error.
Fields of different members that describe the same bytes the same way (`frustum.top` / `perspective.fov`)
become one field valid under either condition. Identifiers in `DAT_IF` and `DAT_COUNT` are resolved
against the containing records, innermost first (for a union, against its `DAT_COMMON` member), and
become `s->path` in generated C functions that run on the already converted parent; scalars are
converted first, then conditional scalars, then pointers, in declaration order (the order is
observable: shared arrays are aliased by whichever pointer reaches them first).

## Adding a type or an archive format

1. Declare the structs in a decomp header with the console layout, one member per field, and annotate
   what a declaration cannot say (counts, unions, terminators, blobs, ids). The annotations cost nothing
   in the CodeWarrior build; run the decomp gate after touching a header.
2. Add the header to `headers` and the type to `roots` in `tools/dat_types.toml` (a type that only
   exists for the port goes in `port/include`; there is none at the moment, `PortSceneData` was folded into the
   game's `SceneData`).
3. Build; read `dat_gen/dat_types_listing.txt`. The generator fails loudly (incomplete pointee,
   unsupported scalar, bit-field, two terminators for one element type, unknown annotation); fix the
   annotation, never the generated file.
4. Files that store plain offsets instead of an HSD relocation table (TPL) are opened with
   `dat_open_flat`; HSD archives with `dat_open`.

## Runtime additions (`src/dat_convert.{h,c}`)

* `dat_open_flat(file, size)` + `dat_convert_root(ctx, &T_TplPalette, 0)`: every non-zero pointer field of a
  flat file is an offset from the start of the file. The TPLs on the disc have `unpacked == 0` in every
  image header; the game's own relocation in `asset_path.c` (`tpl_unpack`) must not run on converted
  data (it adds the file base to the host pointers): the port's asset loader replaces it.
* `dat_blob_extent(p)`: length of the vertex array that starts at `p`, from the converter's record of every
  `DAT_EXTENT` blob. `port_GXSetArray` (`src/compat.c`) passes it to Aurora with `le = false` (the arrays
  stay big-endian); an array nobody registered keeps a guess of 64 KiB (still big-endian), counted at run time.
* `dat_trim(ctx)`: frees the conversion's bookkeeping once `dat_convert_root` has returned (about four times the
  archive's data size), keeping the converted structs and the extent table; chunks of a context are sized by the
  archive (a quarter of its data plus 16 KiB) instead of a fixed 1 MiB. `dat_in_live_data(p)`: is `p` inside the data
  of an open archive (diagnostics). Both are used by `model_host.c` (`model-archives.md`).
* `dat_digest(ctx)`: a hash of everything converted (pointers normalised to offsets), the regression
  oracle for descriptor changes.

## Checks (`archive_test`, from the main checkout's disc files)

    archive_test --files <decomp/orig/GYFEA4/files> --all --scan-models --no-stock --check-extents --tpl

* **Equivalence with the hand-written descriptors** the spike used: both converted all 601 model
  archives; a scratch comparison (not kept: it needed both tables) hashed the converted structs of
  each archive (pointers normalised to offsets inside the arena or the data) and the 601 hashes were
  identical. `archive_test` output matches the spike's numbers: 187 of 187 MONSTER.MRG records and
  414 of 414 SCENE/BATTLE/LOCAL archives converted, 527,901 of 717,872 and 147,024 of 180,314
  relocations explained, 0 unrelocated pointer fields, 0 relocated scalars, 0 untyped, 0 objects reached
  as two types, `HSD_JObjLoadJoint` on 18,395 and 4,503 JObjs, the same animation results. Host
  bytes allocated are identical (14,351,584 of 72,161,552 data bytes for MONSTER.MRG). Digests of this
  version (host layout, two roots): MONSTER 0xA7A2CD21DEAC3A3F, containers 0x06F055217D6379A7; since
  2026-10-08 `scene_data` is converted with all four roots, digests MONSTER 0x38BEE48B2C21F203, containers
  0x597664ACA9C7BDAE, TPL 0x48030BDD2A243C0B (unchanged by `dat_trim` and the chunk sizes). Differences in the
  per-type tally are names (`Vec` for `Vec3`, `floatx4` for `HostMtx`: a matrix is three rows of four,
  so three structs per matrix) and `HSD_TevRegAnim` getting its own descriptor (it shared `ChanAnim`'s).
* **x86 in place**: the same descriptors, same results, and `dat_selfcheck` (file offset == `offsetof`)
  passes for all types.
* **`--check-extents`**: every PObj of every archive (10,182) has its display list walked; for each of
  the 34,622 indexed vertex arrays an extent is recorded and `(highest index + 1) * stride` fits
  inside it (0 too short). (The check had to learn that NBT normals sit in the stream where NRM would,
  before CLR0.)
* **`--tpl`**: the 7 containers in `Texture/*.MRG` hold 293 TPLs (178 + 7 + 23 + 9 + 1 + 57 + 18, the
  counts `asset_path.h` gives), 432 images, 6 with a palette; the image and palette data of every one
  lies inside its TPL and covers `GXGetTexBufferSize` bytes.
* `--full-scene` is obsolete (accepted, ignored): `scene_data` is always converted in full.

## What the unexplained relocations are

The spike left 26.5 % (MONSTER) and 18.5 % (stage containers) of the relocations unexplained.

* `scene_data` is not two pointers: in all 601 archives it is **four**: `models`, `camera`, `lights`
  (NULL-terminated array of `{HSD_LightDesc*, anim list}`, 1,277 light sets, 83 with an animation list)
  and `fog` (`{HSD_FogDesc*, anim list}`, in 41 archives, 10 animated). The game reads the first two and
  nothing reads the others. The descriptor-generator task described them in a port-only type (`PortSceneData`):
  relocations explained go from 73.54 % to 73.73 % (MONSTER) and from 81.54 % to 83.05 % (containers) with no new
  contradiction; the 93 animation lists stay `untyped`. On 2026-10-08 (user permission for annotations in the
  headers) the game's own `SceneData` in `decomp/include/game/model.h` got the two members and the types behind them
  (`SceneLightSet`, `SceneFogSet`) and `port_scene.h` was deleted.
* The rest is data nothing points at: in MONSTER record 0, 8-byte chains `{next, NULL}` (some looping back
  to their head) and 12-byte joint-shaped nodes with NULL third pointers, the shape of empty `RObjAnimJoint`,
  `ShapeAnimDObj` and `MatAnimJoint` trees, referenced from no converted struct; `ModelSetDesc.matanim`
  and `shapeanim` are NULL there. Reachability from the roots was checked with the converter's own
  bookkeeping (`entry points ... 0`), not by a full graph search of the raw words; it is residue the
  game cannot reach, so nothing is lost by not converting it. **UNVERIFIED** for the other 600 archives
  beyond the aggregate percentages.

## Not done

* Light and fog animation lists (`SceneLightSet.anim`, `SceneFogSet.anim`).
* (Done since: TPL loading into the game's asset registry, `tpl-textures.md`; HSD model archives, `model-archives.md`.)
* A generator for the DOL's data tables (`card_data.c` etc.) and the mission/map/save formats.
* Descriptors for archives outside `Model/` and `Texture/` (effect module data, sound).
