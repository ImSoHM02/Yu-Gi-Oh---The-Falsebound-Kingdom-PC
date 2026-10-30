#!/usr/bin/env python3
"""Aurora's starter pipeline cache ("seed") for the PC port: a text listing of GX pipeline configurations <-> initial_pipeline_cache.db.

Aurora compiles a pipeline it has not seen in the background and skips the draws that need it until it is ready. At start it merges
`initial_pipeline_cache.db` from its resources path (the executable's folder) into the player's `pipeline_cache.db` and compiles every
listed configuration in the background, so a first play on a new machine, driver or graphics API skips (almost) nothing.
port/docs/pipeline-seed.md has the whole story; port/tools/make_pipeline_seed.py regenerates the listing.

The repository keeps the listing (`port/data/pipeline_seed.txt`), not the database: one block per pipeline, the fields of Aurora's
`gx::PipelineConfig` (lib/gx/pipeline.hpp, gx.hpp) that differ from their defaults, enum values by name. Every value is GX pipeline state
(TEV, blend, depth, cull, alpha compare, vertex attribute formats, texgens, channels, indirect stages): nothing else is in a configuration.

    pipeline_seed.py listing <pipeline_cache.db>... --gx-enum <GXEnum.h> -o <listing.txt>   merge caches into a listing (first-seen order)
    pipeline_seed.py build <listing.txt> --gx-enum <GXEnum.h> -o <initial_pipeline_cache.db>  the database Aurora reads (the build runs this)
    pipeline_seed.py check <listing.txt> --gx-enum <GXEnum.h>                                parse and re-encode every block
    pipeline_seed.py count <db or listing>...                                                entries per file and the union

The byte layout below mirrors the Aurora pin (port/cmake/AuroraPin.cmake). Aurora checks the configuration version and size of every row
and ignores rows that do not fit, so a stale seed costs nothing but its file; still, regenerate the listing whenever the pin changes
(`listing` refuses a database whose blobs do not match this layout, and the version numbers here must follow Aurora's).
"""
import argparse
import os
import re
import sqlite3
import struct
import sys

SCHEMA = 1  # pipeline_cache.cpp PipelineCacheSchema
TYPE_CLEAR, TYPE_GX = 0, 1  # pipeline_cache.hpp ShaderType
GX_VERSION, GX_SIZE = 13, 2772  # lib/gx/pipeline.hpp GXPipelineConfigVersion, sizeof(gx::PipelineConfig) on 64-bit little-endian
CLEAR_VERSION, CLEAR_SIZE = 5, 8  # lib/gfx/clear.hpp ClearPipelineConfigVersion, sizeof(clear::PipelineConfig)
TYPE_NAMES = {TYPE_CLEAR: 'clear', TYPE_GX: 'gx'}
TYPE_IDS = {v: k for k, v in TYPE_NAMES.items()}


# ---------------------------------------------------------------------------------------------------------------------------------
# GX enum names, read from the pinned Aurora's include/dolphin/gx/GXEnum.h
# ---------------------------------------------------------------------------------------------------------------------------------
class Enums:
    def __init__(self, path):
        self.by_type = {}  # type -> (prefix, {value: short name}, {short name: value})
        if path is None:
            return
        text = open(path, encoding='utf-8').read()
        text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
        text = re.sub(r'//[^\n]*', '', text)
        env = {}
        for m in re.finditer(r'^\s*#define\s+(\w+)\s+(0x[0-9A-Fa-f]+|\d+)\s*$', text, flags=re.M):
            env[m.group(1)] = int(m.group(2), 0)
        for m in re.finditer(r'typedef\s+enum\s*\w*\s*\{(.*?)\}\s*(\w+)\s*;', text, flags=re.S):
            body, tname = m.group(1), m.group(2)
            values, nxt = [], 0
            for item in body.split(','):
                item = item.strip()
                if not item:
                    continue
                if '=' in item:
                    name, expr = (s.strip() for s in item.split('=', 1))
                    try:
                        val = int(eval(expr, {'__builtins__': {}}, env))  # trusted header of the pinned Aurora
                    except Exception:
                        values = None
                        break
                else:
                    name, val = item, nxt
                env[name] = val
                values.append((name, val))
                nxt = val + 1
            if not values:
                continue
            names = [n for n, _ in values if not n.startswith('GX_MAX_') and not n.endswith('_NULL')] or [n for n, _ in values]
            prefix = os.path.commonprefix(names)
            prefix = prefix[:prefix.rfind('_') + 1] if '_' in prefix else ''
            v2n, n2v = {}, {}
            for n, v in values:
                short = n[len(prefix):]
                if not short or short[0].isdigit():
                    short = n  # GX_TEVSTAGE0 -> keep the whole name when the rest would start with a digit
                n2v[short] = v
                n2v[n] = v
                v2n.setdefault(v, short)  # aliases: the first name wins
            self.by_type[tname] = (prefix, v2n, n2v)

    def name(self, tname, v):
        e = self.by_type.get(tname)
        if e is None or v not in e[1]:
            return str(v)
        return e[1][v]

    def value(self, tname, s):
        if re.fullmatch(r'-?(0x[0-9A-Fa-f]+|\d+)', s):
            return int(s, 0)
        e = self.by_type.get(tname)
        if e is None or s not in e[2]:
            raise ValueError(f'unknown {tname} name {s!r}')
        return e[2][s]

    def default(self, tname, sym):
        """A default given as a symbol (GX_CC_ZERO); 0 when the header is not loaded (only the listing's size changes)."""
        if isinstance(sym, int):
            return sym
        e = self.by_type.get(tname)
        if e is None:
            return 0
        return e[2].get(sym, 0)


# ---------------------------------------------------------------------------------------------------------------------------------
# Layout of gx::PipelineConfig and clear::PipelineConfig at the Aurora pin (x86-64 and arm64: little-endian, enums are 4 bytes)
# ---------------------------------------------------------------------------------------------------------------------------------
class Leaf:
    """One field: `count` values of `fmt` (struct code) at `off`; written as one value or a comma list."""

    def __init__(self, path, off, fmt, count, enum, default):
        self.path, self.off, self.fmt, self.count, self.enum, self.default = path, off, fmt, count, enum, default
        self.size = struct.calcsize('<' + fmt) * count


def gx_layout():
    leaves = []
    off = 0

    def add(path, fmt, enum=None, default=0, count=1):
        nonlocal off
        leaf = Leaf(path, off, fmt, count, enum, default)
        leaves.append(leaf)
        off += leaf.size

    def e(path, enum, default=0):
        add(path, 'i', enum, default)

    add('version', 'I', None, GX_VERSION)
    add('msaaSamples', 'I', None, 1)
    s = 'shaderConfig.'
    add(s + 'fogType', 'B', 'GXFogType', 'GX_FOG_NONE')
    add(s + 'vtxStride', 'B')
    add(s + 'lineMode|fogRangeEnabled|pad1', 'B')  # bit-fields lineMode:2, fogRangeEnabled:1, pad1:5 (split when printed)
    add(s + 'pad2', 'B')
    for i in range(26):  # GX_VA_MAX_ATTR
        p = f'{s}attrs[{i}].'
        add(p + 'attrType', 'B', 'GXAttrType', 'GX_NONE')
        add(p + 'cnt', 'B', None, 0xFF)
        add(p + 'compType', 'B', None, 0xFF)  # GXCompType: the same numbers name a component type or a colour format
        add(p + 'offset', 'B')
        add(p + 'stride', 'B')
        add(p + 'frac', 'B')
        add(p + 'le', 'B', None, 1)
        add(p + 'nbt3', 'B')
    for i in range(4):  # GX_MAX_TEVSWAP
        add(f'{s}tevSwapTable[{i}].chans', 'i', 'GXTevColorChan', ('GX_CH_RED', 'GX_CH_GREEN', 'GX_CH_BLUE', 'GX_CH_ALPHA'), 4)
    for i in range(16):  # GX_MAX_TEVSTAGE
        p = f'{s}tevStages[{i}].'
        add(p + 'colorPass', 'i', 'GXTevColorArg', ('GX_CC_ZERO',) * 4, 4)
        add(p + 'alphaPass', 'i', 'GXTevAlphaArg', ('GX_CA_ZERO',) * 4, 4)
        for op in ('colorOp', 'alphaOp'):
            e(f'{p}{op}.op', 'GXTevOp', 'GX_TEV_ADD')
            e(f'{p}{op}.bias', 'GXTevBias', 'GX_TB_ZERO')
            e(f'{p}{op}.scale', 'GXTevScale', 'GX_CS_SCALE_1')
            e(f'{p}{op}.outReg', 'GXTevRegID', 'GX_TEVPREV')
            add(f'{p}{op}.clamp', 'B', None, 1)
            add(f'{p}{op}._p', 'B', None, 0, 3)
        e(p + 'kcSel', 'GXTevKColorSel', 'GX_TEV_KCSEL_1')
        e(p + 'kaSel', 'GXTevKAlphaSel', 'GX_TEV_KASEL_1')
        e(p + 'texCoordId', 'GXTexCoordID', 'GX_TEXCOORD_NULL')
        e(p + 'texMapId', 'GXTexMapID', 'GX_TEXMAP_NULL')
        e(p + 'channelId', 'GXChannelID', 'GX_COLOR_NULL')
        e(p + 'tevSwapRas', 'GXTevSwapSel', 'GX_TEV_SWAP0')
        e(p + 'tevSwapTex', 'GXTevSwapSel', 'GX_TEV_SWAP0')
        e(p + 'indTexStage', 'GXIndTexStageID', 'GX_INDTEXSTAGE0')
        e(p + 'indTexFormat', 'GXIndTexFormat', 'GX_ITF_8')
        e(p + 'indTexBiasSel', 'GXIndTexBiasSel', 'GX_ITB_NONE')
        e(p + 'indTexAlphaSel', 'GXIndTexAlphaSel', 'GX_ITBA_OFF')
        e(p + 'indTexMtxId', 'GXIndTexMtxID', 'GX_ITM_OFF')
        e(p + 'indTexWrapS', 'GXIndTexWrap', 'GX_ITW_OFF')
        e(p + 'indTexWrapT', 'GXIndTexWrap', 'GX_ITW_OFF')
        add(p + 'indTexUseOrigLOD', 'B')
        add(p + 'indTexAddPrev', 'B')
        add(p + '_p', 'B', None, 0, 2)
    add(s + 'tevStageCount', 'I')
    for i in range(4):  # MaxColorChannels
        p = f'{s}colorChannels[{i}].'
        e(p + 'matSrc', 'GXColorSrc', 'GX_SRC_REG')
        e(p + 'ambSrc', 'GXColorSrc', 'GX_SRC_REG')
        e(p + 'diffFn', 'GXDiffuseFn', 'GX_DF_NONE')
        e(p + 'attnFn', 'GXAttnFn', 'GX_AF_NONE')
        add(p + 'lightingEnabled', 'B')
        add(p + '_p', 'B', None, 0, 3)
    for i in range(8):  # GX_MAX_TEXCOORD
        p = f'{s}tcgs[{i}].'
        e(p + 'type', 'GXTexGenType', 'GX_TG_MTX2x4')
        e(p + 'src', 'GXTexGenSrc', 'GX_MAX_TEXGENSRC')
        e(p + 'mtx', 'GXTexMtx', 'GX_IDENTITY')
        e(p + 'postMtx', 'GXPTTexMtx', 'GX_PTIDENTITY')
        add(p + 'normalize', 'B')
        add(p + 'embossSrc', 'B')
        add(p + '_p', 'B', None, 0, 2)
    p = s + 'alphaCompare.'
    e(p + 'comp0', 'GXCompare', 'GX_ALWAYS')
    add(p + 'ref0', 'I')
    e(p + 'op', 'GXAlphaOp', 'GX_AOP_AND')
    e(p + 'comp1', 'GXCompare', 'GX_ALWAYS')
    add(p + 'ref1', 'I')
    for i in range(4):  # GX_MAX_INDTEXSTAGE
        p = f'{s}indStages[{i}].'
        e(p + 'texCoordId', 'GXTexCoordID')
        e(p + 'texMapId', 'GXTexMapID')
        e(p + 'scaleS', 'GXIndTexScale')
        e(p + 'scaleT', 'GXIndTexScale')
    add(s + 'numIndStages', 'I')
    e('depthFunc', 'GXCompare')
    e('cullMode', 'GXCullMode')
    e('blendMode', 'GXBlendMode')
    e('blendFacSrc', 'GXBlendFactor')
    e('blendFacDst', 'GXBlendFactor')
    e('blendOp', 'GXLogicOp')
    add('dstAlpha', 'I')
    add('polygonOffsetBits', 'I')
    add('polygonOffsetScaleBits', 'I')
    add('polygonOffsetClampBits', 'I')
    add('depthCompare', 'B')
    add('depthUpdate', 'B')
    add('alphaUpdate', 'B')
    add('colorUpdate', 'B')
    assert off == GX_SIZE, f'gx::PipelineConfig layout is {off} bytes, expected {GX_SIZE}'
    return leaves


def clear_layout():
    leaves = [Leaf('version', 0, 'I', 1, None, CLEAR_VERSION), Leaf('clearColor', 4, 'B', 1, None, 1),
              Leaf('clearAlpha', 5, 'B', 1, None, 1), Leaf('clearDepth', 6, 'B', 1, None, 1), Leaf('_pad', 7, 'B', 1, None, 0)]
    assert sum(lf.size for lf in leaves) == CLEAR_SIZE
    return leaves


LAYOUTS = {TYPE_GX: (GX_VERSION, GX_SIZE, gx_layout()), TYPE_CLEAR: (CLEAR_VERSION, CLEAR_SIZE, clear_layout())}
BITS = (('lineMode', 0, 2), ('fogRangeEnabled', 2, 1), ('pad1', 3, 5))


def group_of(path):
    """The block line a field is printed on: its array element, `shaderConfig`, or `config` (the top level)."""
    i = path.rfind(']')
    if i >= 0:
        return path[:i + 1], path[i + 2:]
    if path.startswith('shaderConfig.'):
        rest = path[len('shaderConfig.'):]
        if '.' in rest:
            g, k = rest.split('.', 1)
            return 'shaderConfig.' + g, k
        return 'shaderConfig', rest
    return 'config', path


def leaf_default(enums, leaf):
    d = leaf.default
    if leaf.count == 1:
        return [enums.default(leaf.enum, d)]
    if isinstance(d, tuple):
        return [enums.default(leaf.enum, x) for x in d]
    return [enums.default(leaf.enum, d)] * leaf.count


def decode(enums, typ, blob):
    """Blob -> [(group, [key=value, ...])] for the fields that differ from the defaults."""
    version, size, leaves = LAYOUTS[typ]
    if len(blob) != size:
        raise ValueError(f'{TYPE_NAMES[typ]} config of {len(blob)} bytes, the layout has {size}')
    groups = {}
    order = []
    for leaf in leaves:
        vals = list(struct.unpack_from('<' + leaf.fmt * leaf.count, blob, leaf.off))
        g, key = group_of(leaf.path)
        if key == 'lineMode|fogRangeEnabled|pad1':
            items = [f'{n}={(vals[0] >> sh) & ((1 << w) - 1)}' for n, sh, w in BITS if (vals[0] >> sh) & ((1 << w) - 1)]
        elif vals == leaf_default(enums, leaf):
            items = []
        else:
            items = [key + '=' + ','.join(enums.name(leaf.enum, v) if leaf.enum else str(v) for v in vals)]
        if items:
            if g not in groups:
                groups[g] = []
                order.append(g)
            groups[g].extend(items)
    return [(g, groups[g]) for g in order]


def encode(enums, typ, lines):
    """[(group, [key=value, ...])] -> blob (fields not listed take their defaults)."""
    version, size, leaves = LAYOUTS[typ]
    blob = bytearray(size)
    by_path = {}
    for leaf in leaves:
        struct.pack_into('<' + leaf.fmt * leaf.count, blob, leaf.off, *leaf_default(enums, leaf))
        by_path[leaf.path] = leaf
    for g, items in lines:
        for item in items:
            key, val = item.split('=', 1)
            if key in ('lineMode', 'fogRangeEnabled', 'pad1') and g == 'shaderConfig':
                leaf = by_path['shaderConfig.lineMode|fogRangeEnabled|pad1']
                _, sh, w = next(b for b in BITS if b[0] == key)
                v = int(val, 0)
                cur = blob[leaf.off] & ~(((1 << w) - 1) << sh)
                blob[leaf.off] = cur | ((v & ((1 << w) - 1)) << sh)
                continue
            path = key if g == 'config' else f'{g}.{key}'
            leaf = by_path.get(path)
            if leaf is None:
                raise ValueError(f'unknown field {path}')
            vals = [enums.value(leaf.enum, x) for x in val.split(',')]
            if len(vals) != leaf.count:
                raise ValueError(f'{path}: {len(vals)} values, expected {leaf.count}')
            struct.pack_into('<' + leaf.fmt * leaf.count, blob, leaf.off, *vals)
    return bytes(blob)


# ---------------------------------------------------------------------------------------------------------------------------------
# Databases and listings
# ---------------------------------------------------------------------------------------------------------------------------------
def read_db(path):
    """Rows (type, hash, version, blob, first_frame_used) of a pipeline_cache.db, in Aurora's load order."""
    con = sqlite3.connect(f'file:{path}?mode=ro', uri=True)
    try:
        rows = con.execute('SELECT type, hash, config_version, config, first_frame_used FROM pipeline_cache '
                           'ORDER BY first_frame_used, rowid').fetchall()
    finally:
        con.close()
    return [(t, h & 0xFFFFFFFFFFFFFFFF, v, bytes(b), f) for t, h, v, b, f in rows]


HEADER = """# Aurora starter pipeline cache for the PC port (port/docs/pipeline-seed.md). Generated by port/tools/make_pipeline_seed.py;
# the build turns it into initial_pipeline_cache.db next to yugioh_fk.exe (port/tools/pipeline_seed.py build).
# Each block is one pipeline: `<type> <hash>` (Aurora's xxh3 of the configuration; only a database key), then the fields of
# Aurora's gx::PipelineConfig that differ from their defaults, one line per array element. GX pipeline state only.
# Blocks are in warm-up order (Aurora compiles them in this order at start).
"""


def write_listing(enums, entries, out, note=''):
    """entries: [(type, hash, blob)] in warm-up order."""
    lines = [HEADER.rstrip('\n')]
    if note:
        lines += ['# ' + x for x in note.splitlines()]
    lines.append(f'# layout gx {GX_VERSION} {GX_SIZE} clear {CLEAR_VERSION} {CLEAR_SIZE}')
    lines.append(f'# entries {len(entries)}')
    for typ, h, blob in entries:
        lines.append('')
        lines.append(f'{TYPE_NAMES[typ]} {h:016x}')
        for g, items in decode(enums, typ, blob):
            lines.append(f'  {g} ' + ' '.join(items))
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')


def read_listing(enums, path):
    entries = []
    layout_seen = False
    cur = None
    for n, raw in enumerate(open(path, encoding='utf-8'), 1):
        line = raw.rstrip('\n')
        if line.startswith('# layout '):
            want = f'# layout gx {GX_VERSION} {GX_SIZE} clear {CLEAR_VERSION} {CLEAR_SIZE}'
            if line.strip() != want:
                raise SystemExit(f'{path}:{n}: {line.strip()!r} does not match this tool ({want!r}); regenerate the listing')
            layout_seen = True
            continue
        if not line.strip() or line.startswith('#'):
            continue
        if not line.startswith(' '):
            typ, h = line.split()
            cur = [TYPE_IDS[typ], int(h, 16), []]
            entries.append(cur)
            continue
        parts = line.split()
        cur[2].append((parts[0], parts[1:]))
    if not layout_seen:
        raise SystemExit(f'{path}: no "# layout" line')
    out = []
    for typ, h, lines in entries:
        try:
            out.append((typ, h, encode(enums, typ, lines)))
        except ValueError as ex:
            raise SystemExit(f'{path}: block {h:016x}: {ex}')
    return out


def build_db(entries, out):
    tmp = out + '.tmp'
    if os.path.exists(tmp):
        os.remove(tmp)
    con = sqlite3.connect(tmp)
    con.executescript("""
CREATE TABLE aurora_schema(value INTEGER);
CREATE TABLE pipeline_cache (
  type INTEGER NOT NULL,
  hash INTEGER NOT NULL,
  config_version INTEGER NOT NULL,
  config_size INTEGER NOT NULL,
  config BLOB NOT NULL,
  first_frame_used INTEGER NOT NULL,
  PRIMARY KEY (type, hash)
);
CREATE INDEX pipeline_cache_load_order_idx ON pipeline_cache(type, config_version, first_frame_used);
""")
    con.execute('INSERT INTO aurora_schema VALUES (?)', (SCHEMA,))
    for order, (typ, h, blob) in enumerate(entries):
        version = struct.unpack_from('<I', blob, 0)[0]
        hs = h - (1 << 64) if h >= (1 << 63) else h  # sqlite INTEGER is signed; Aurora binds the hash with sqlite3_bind_int64
        con.execute('INSERT INTO pipeline_cache VALUES (?, ?, ?, ?, ?, ?)', (typ, hs, version, len(blob), blob, order))
    con.commit()
    con.execute('VACUUM')
    con.close()
    os.replace(tmp, out)


def merge_dbs(paths):
    """Union of several caches by (type, hash): each run's pipelines in its own first-use order, runs in the order given."""
    seen = set()
    entries = []
    for p in paths:
        for typ, h, version, blob, _ in read_db(p):
            if typ not in LAYOUTS:
                raise SystemExit(f'{p}: pipeline type {typ} is not in this tool (RmlUi is off in the port)')
            want_v, want_size, _ = LAYOUTS[typ]
            if version != want_v or len(blob) != want_size:
                raise SystemExit(f'{p}: a {TYPE_NAMES[typ]} row has version {version} and {len(blob)} bytes; this tool has {want_v} and '
                                 f'{want_size}: update the layout in pipeline_seed.py to the Aurora pin')
            if (typ, h) in seen:
                continue
            seen.add((typ, h))
            entries.append((typ, h, blob))
    return entries


def roundtrip(enums, entries):
    bad = 0
    for typ, h, blob in entries:
        if encode(enums, typ, decode(enums, typ, blob)) != blob:
            bad += 1
    return bad


def keys_of(path, enums):
    if path.endswith('.txt'):
        return {(t, h) for t, h, _ in read_listing(enums, path)}
    return {(t, h) for t, h, _, _, _ in read_db(path)}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    a = sub.add_parser('listing')
    a.add_argument('dbs', nargs='+')
    a.add_argument('--gx-enum', required=True)
    a.add_argument('--note', default='')
    a.add_argument('-o', '--out', required=True)
    b = sub.add_parser('build')
    b.add_argument('listing')
    b.add_argument('--gx-enum', required=True)
    b.add_argument('-o', '--out', required=True)
    c = sub.add_parser('check')
    c.add_argument('listing')
    c.add_argument('--gx-enum', required=True)
    d = sub.add_parser('count')
    d.add_argument('files', nargs='+')
    d.add_argument('--gx-enum')
    args = ap.parse_args(argv)
    enums = Enums(args.gx_enum)

    if args.cmd == 'listing':
        entries = merge_dbs(args.dbs)
        bad = roundtrip(enums, entries)
        if bad:
            raise SystemExit(f'{bad} of {len(entries)} configurations do not survive decode/encode: the layout is wrong')
        write_listing(enums, entries, args.out, args.note)
        if [(t, h, bl) for t, h, bl in read_listing(enums, args.out)] != entries:
            raise SystemExit('the written listing does not read back to the same configurations')
        print(f'{args.out}: {len(entries)} pipelines ({sum(1 for e in entries if e[0] == TYPE_GX)} gx, '
              f'{sum(1 for e in entries if e[0] == TYPE_CLEAR)} clear)')
    elif args.cmd == 'build':
        entries = read_listing(enums, args.listing)
        build_db(entries, args.out)
        print(f'{args.out}: {len(entries)} pipelines')
    elif args.cmd == 'check':
        entries = read_listing(enums, args.listing)
        bad = roundtrip(enums, entries)
        print(f'{args.listing}: {len(entries)} pipelines, {bad} that do not round-trip')
        return 1 if bad else 0
    elif args.cmd == 'count':
        union = set()
        for p in args.files:
            k = keys_of(p, enums)
            new = len(k - union)
            union |= k
            print(f'{p}: {len(k)} pipelines, {new} new, union {len(union)}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
