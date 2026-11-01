#!/usr/bin/env python3
"""Check that the effect modules' views of one memory area agree on the 64-bit host (docs/effects.md).

The effect sources were laid out for the console (32-bit pointers). A module's work area is seen through several
struct types at once: the top-level work struct, "host" and "scratch" views made of a few fields and `u8 padN[]`
fillers whose sizes are console offsets, and shared bodies that take a `(T*)` cast of the same address. A pointer
member (`GameTexBuf* tex`) is 8 bytes on x64 and 4 on the console, so two views that do not have the same pointers
before a field put that field at different offsets on the host, and one view then reads what the other wrote
somewhere else. This tool finds those pairs:

  1. clang is run over the generated wrapper of every module (the CMake build's gen directory) for x64 and for
     i686, which has the console's pointer width, and `-fdump-record-layouts-complete` gives both layouts of every struct;
  2. the AST (JSON) gives every cast, explicit or implicit, between two different struct types at the same address
     (and a few raw `(u8*)ptr + offset` forms, listed for review);
  3. for each pair (dst, src) the leaves of dst are laid over the leaves of src in the 32-bit layout (a leaf of dst
     that starts inside a leaf of src, a `u8 pad[]` filler or a named field, aliases it), and the same two leaves must
     alias at the same byte on x64. A leaf that does not is reported.

  python tools/effect_views.py --build-dir <cmake build dir> [--modules b012 z310 ...] [--jobs 8] [--out report.txt]

It reads the sources only; nothing is written next to them.
"""
import argparse
import concurrent.futures as cf
import json
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from vcenv import msvc_env  # noqa: E402

sys.path.insert(0, str(HERE))
from port_paths import DECOMP_ROOT, PORT_ROOT  # noqa: E402
ROOT = DECOMP_ROOT
CLANG = r"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin\clang.exe"


def clang_cmd(arch, wrapper, aurora, extra):
    target = "x86_64-pc-windows-msvc" if arch == "x64" else "i686-pc-windows-msvc"
    return [CLANG, f"--target={target}", "-x", "c", "-std=gnu11", "-fms-extensions", "-fms-compatibility", "-Wno-everything",
            "-ferror-limit=0", "-DTARGET_PC=1", "-DVERSION_GYFEA4", "-DBUILD_VERSION=0", "-DNDEBUG=1", "-D_CRT_SECURE_NO_WARNINGS",
            "-DAURORA=1", "-DPORT_GX3D_TRACE=1", "-include", str(PORT_ROOT / "include/port_prelude.h"),
            "-include", str(PORT_ROOT / "include/port_effect_prelude.h"), "-Wno-int-conversion",
            "-I", str(PORT_ROOT / "include"), "-I", str(Path(aurora) / "include"), "-I", str(ROOT / "src"),
            "-I", str(ROOT / "include"), "-I", str(ROOT / "src/sysdolphin/baselib"),
            "-fsyntax-only"] + extra + [str(wrapper)]


# ---- record layouts --------------------------------------------------------------------------------------------------

LAYOUT_LINE = re.compile(r"^\s*(\d+)(?::[\d-]+)? \| ( *)(.*)$")


class Rec:
    def __init__(self, name):
        self.name = name
        self.size = 0
        self.leaves = []  # (path, offset, type text, is_pointer, is_pad)


def parse_layouts(text):
    recs = {}
    cur = None
    lines = []
    for line in text.splitlines():
        if line.startswith("*** Dumping AST Record Layout"):
            if cur is not None:
                finish(recs, cur, lines)
            cur, lines = True, []
            continue
        if cur is None:
            continue
        m = re.match(r"^\s*\| \[sizeof=(\d+)", line)
        if m:
            lines.append(("size", int(m.group(1))))
            continue
        m = LAYOUT_LINE.match(line)
        if m:
            lines.append((int(m.group(1)), len(m.group(2)), m.group(3)))
    if cur is not None:
        finish(recs, cur, lines)
    return recs


def finish(recs, cur, lines):
    if not lines or lines[0][0] == "size":
        return
    body = [l for l in lines if l[0] != "size"]
    size = next((l[1] for l in lines if l[0] == "size"), 0)
    first = body[0][2]
    m = re.match(r"(?:struct|union|class) (.*)", first)
    if not m:
        return
    rec = Rec(m.group(1).strip())
    rec.size = size
    # flatten: a line with a deeper line after it is a container
    stack = []  # (indent, name)
    n = len(body)
    for i in range(1, n):
        off, ind, txt = body[i]
        nxt_deeper = i + 1 < n and body[i + 1][1] > ind
        while stack and stack[-1][0] >= ind:
            stack.pop()
        name = txt.split()[-1] if txt.split() else "?"
        path = ".".join([s[1] for s in stack] + [name])
        if nxt_deeper:
            stack.append((ind, name))
            continue
        is_ptr = bool(re.search(r"\*\s+\S+$", txt)) and "[" not in txt.split()[0]
        is_pad = bool(re.match(r"u8\[\d+\] pad|unsigned char\[\d+\] pad", txt))
        rec.leaves.append((path, off, txt, is_ptr, is_pad))
    recs.setdefault(rec.name, rec)


def territories(rec):
    """[(start, end)] per leaf: a leaf owns the bytes up to the next leaf (the last one up to the record's end)."""
    out = []
    n = len(rec.leaves)
    for i, leaf in enumerate(rec.leaves):
        end = rec.size
        for j in range(i + 1, n):
            if rec.leaves[j][1] > leaf[1]:
                end = rec.leaves[j][1]
                break
        out.append((leaf[1], end))
    return out


# ---- AST ------------------------------------------------------------------------------------------------------------

def decode_all(text):
    dec = json.JSONDecoder()
    i, out = 0, []
    while i < len(text):
        while i < len(text) and text[i].isspace():
            i += 1
        if i >= len(text) or text[i] != "{":
            break
        try:
            o, j = dec.raw_decode(text, i)
        except json.JSONDecodeError:
            break
        out.append(o)
        i = j
    return out


def walk(n):
    yield n
    for c in n.get("inner", []) or []:
        if isinstance(c, dict):
            yield from walk(c)


def rec_of(qual):
    """'struct FxFoo *' or 'FxFoo *' -> 'FxFoo' (one level of pointer only), else None."""
    q = qual.replace("const ", "").replace("volatile ", "").strip()
    if not q.endswith("*") or q.count("*") != 1:
        return None
    q = q[:-1].strip()
    q = re.sub(r"^(struct|union) ", "", q)
    if q in ("void", "char", "unsigned char", "u8", "s8", "int", "unsigned int", "float", "f32", "u32", "s32", "s16", "u16", "double"):
        return None
    if "(" in q or "[" in q:
        return None
    return q


def base_expr(n):
    while n.get("kind") in ("ImplicitCastExpr", "ParenExpr", "CStyleCastExpr") and n.get("inner"):
        n = n["inner"][0]
    return n


def line_of(node, wrapper_src):
    r = node.get("range", {}).get("begin", {})
    loc = r.get("includedFrom", {}).get("file", "")
    return f"{Path(loc).name if loc else '?'}:{r.get('line', '?')}"


def walk_fn(n, fn=None):
    """Like walk, but yields (node, name of the enclosing function)."""
    if n.get("kind") == "FunctionDecl":
        fn = n.get("name")
    yield n, fn
    for c in n.get("inner", []) or []:
        if isinstance(c, dict):
            yield from walk_fn(c, fn)


def collect_casts(objs):
    """[(dst record, src record, kind, where, enclosing function, is a stack object)] for pointer casts between two different
    struct types at the same address."""
    out = []
    raw = []
    for o in objs:
        for n, fn in walk_fn(o):
            k = n.get("kind")
            if k not in ("CStyleCastExpr", "ImplicitCastExpr") or n.get("castKind") != "BitCast" or not n.get("inner"):
                continue
            dst = rec_of(n.get("type", {}).get("qualType", ""))
            child = n["inner"][0]
            src = rec_of(child.get("type", {}).get("qualType", ""))
            b = base_expr(child)
            bk = b.get("kind")
            if dst and src and dst != src:
                # the operand must be the address itself, not a pointer computed from it
                if bk in ("DeclRefExpr", "MemberExpr", "ArraySubscriptExpr", "UnaryOperator", "CallExpr"):
                    simple = not (bk == "UnaryOperator" and b.get("opcode") not in ("&", "*"))
                    local = False
                    if bk == "UnaryOperator" and b.get("opcode") == "&" and b.get("inner"):
                        ref = base_expr(b["inner"][0])
                        decl = ref.get("referencedDecl", {}) if ref.get("kind") == "DeclRefExpr" else {}
                        local = decl.get("kind") == "VarDecl" and decl.get("storageClass") != "static"
                    if simple:
                        out.append((dst, src, k, bk, fn, local))
                elif bk == "BinaryOperator":
                    raw.append((dst, src, "arith"))
            elif dst is None and src and n.get("type", {}).get("qualType", "").replace("const ", "") in ("u8 *", "char *", "unsigned char *"):
                raw.append((n.get("type", {}).get("qualType"), src, "to-bytes"))
    return out, raw


# ---- the check ------------------------------------------------------------------------------------------------------

def check_pair(dst, src, l32, l64):
    """Reports for the overlay of `dst` on `src` (both at the same address)."""
    reports = []
    d32, s32, d64, s64 = l32.get(dst), l32.get(src), l64.get(dst), l64.get(src)
    if None in (d32, s32, d64, s64):
        return ["unresolved: " + ", ".join(n for n, r in ((dst, d32), (src, s32)) if r is None)]
    if len(d32.leaves) != len(d64.leaves) or len(s32.leaves) != len(s64.leaves):
        return [f"leaf lists differ between the two layouts ({dst}/{src})"]
    ts32 = territories(s32)
    for a, b in ((0, 1), (1, 0)):
        # a == 0: lay dst's leaves over src; a == 1: lay src's leaves over dst
        X32, X64, Y32, Y64 = (d32, d64, s32, s64) if a == 0 else (s32, s64, d32, d64)
        tY = territories(Y32)
        for i, leaf in enumerate(X32.leaves):
            off32 = leaf[1]
            off64 = X64.leaves[i][1]
            if leaf[4]:
                continue  # a pad filler of X says nothing about its own contents
            for j, (lo, hi) in enumerate(tY):
                if lo <= off32 < hi:
                    rel = off32 - lo
                    if off64 != Y64.leaves[j][1] + rel:
                        reports.append(f"{X32.name}.{leaf[0]} (console 0x{off32:X}, x64 0x{off64:X}) overlays "
                                       f"{Y32.name}.{Y32.leaves[j][0]} (console 0x{Y32.leaves[j][1]:X}, x64 0x{Y64.leaves[j][1]:X})"
                                       f" + 0x{rel:X}: x64 puts them {off64 - Y64.leaves[j][1] - rel:+d} bytes apart")
                    break
    return reports


def effect_record_names():
    """Names of the struct types the effect sources and headers define (Fx*, B###*, Z###*, ...)."""
    names = set()
    pat = re.compile(r"struct\s+([A-Za-z_]\w*)\s*\{|\}\s*([A-Za-z_]\w*);")
    for root in (ROOT / "include/effect", ROOT / "src/effect"):
        for p in root.rglob("*"):
            if p.suffix in (".h", ".c", ".inc"):
                for m in pat.finditer(p.read_text(errors="replace")):
                    names.add(m.group(1) or m.group(2))
    return names


def layout_diffs(recs32, recs64, names):
    """Effect structs whose x64 layout differs from the 32-bit one: [(record, first differing leaf, console offset, x64 offset)]."""
    out = []
    for rname in sorted(names):
        r32, r64 = recs32.get(rname), recs64.get(rname)
        if r32 is None or r64 is None:
            continue
        if len(r32.leaves) != len(r64.leaves):
            out.append((rname, "(leaf lists differ)", 0, 0))
            continue
        for l32, l64 in zip(r32.leaves, r64.leaves):
            if l32[1] != l64[1]:
                out.append((rname, l32[0], l32[1], l64[1]))
                break
        else:
            if r32.size != r64.size:
                out.append((rname, "(size)", r32.size, r64.size))
    return out


def run_module(mod, gen_dir, aurora, env, outdir):
    wrapper = Path(gen_dir) / "effect" / f"{mod}.c"
    res = {}
    for arch in ("x64", "x86"):
        r = subprocess.run(clang_cmd(arch, wrapper, aurora, ["-Xclang", "-fdump-record-layouts-complete"]), capture_output=True,
                           text=True, env=env, errors="replace")
        res[arch] = parse_layouts(r.stdout)
    objs = []
    for filt in ("fx", "fn_", "unresolved"):
        r = subprocess.run(clang_cmd("x64", wrapper, aurora, ["-Xclang", "-ast-dump=json", "-Xclang", f"-ast-dump-filter={filt}"]),
                           capture_output=True, text=True, env=env, errors="replace")
        objs += decode_all(r.stdout)
    casts, raw = collect_casts(objs)
    pairs = sorted({(d, s) for d, s, _, _, _, _ in casts})
    # a view that is bigger than the stack object it looks at reads and writes past it (the stack frame of the console
    # had room, the C frame may not: check the size against the original's frame)
    overruns = []
    for d, s, _k, _w, fn, local in casts:
        r_d, r_s = res["x64"].get(d), res["x64"].get(s)
        if local and r_d and r_s and r_d.size > r_s.size:
            overruns.append((fn, d, r_d.size, s, r_s.size))
    overruns = sorted(set(overruns))
    findings = []
    for d, s in pairs:
        rep = check_pair(d, s, res["x86"], res["x64"])
        if rep:
            findings.append((d, s, rep))
    wide = layout_diffs(res["x86"], res["x64"], EFFECT_NAMES)
    return mod, pairs, findings, sorted(set(raw)), wide, overruns


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--aurora", default=os.environ.get("PORT_AURORA_DIR") or str(PORT_ROOT / "build/port-eval/aurora"))
    ap.add_argument("--modules", nargs="*")
    ap.add_argument("--jobs", type=int, default=8)
    ap.add_argument("--out")
    args = ap.parse_args()

    global EFFECT_NAMES
    EFFECT_NAMES = effect_record_names()
    gen_dir = Path(args.build_dir) / "gen" / "effect_modules"
    mods = args.modules or sorted(p.stem for p in (gen_dir / "effect").glob("*.c"))
    env = msvc_env("x64")
    lines = []
    total_pairs = bad_pairs = total_wide = total_over = 0
    with cf.ThreadPoolExecutor(max_workers=args.jobs) as ex:
        for mod, pairs, findings, raw, wide, overruns in ex.map(lambda m: run_module(m, gen_dir, args.aurora, env, None), mods):
            total_pairs += len(pairs)
            bad_pairs += len(findings)
            lines.append(f"== {mod}: {len(pairs)} struct views, {len(findings)} disagree, {len(raw)} raw casts")
            for d, s, rep in findings:
                lines.append(f"  view {d} of {s}:")
                for r in rep[:12]:
                    lines.append(f"    {r}")
                if len(rep) > 12:
                    lines.append(f"    ... {len(rep) - 12} more")
            for r in raw:
                lines.append(f"  raw: {r}")
            for fn, d, ds, s, ss in overruns:
                lines.append(f"  OVERRUN RISK in {fn}: view {d} is 0x{ds:X} bytes but the stack object {s} it looks at is 0x{ss:X}")
                total_over += 1
            for r in wide:
                lines.append(f"  layout differs from the console: {r[0]}.{r[1]} (console 0x{r[2]:X}, x64 0x{r[3]:X})")
                total_wide += 1
            print(lines[-1] if not findings else f"{mod}: {len(findings)} disagreeing views", flush=True)
    lines.append(f"total: {total_pairs} views, {bad_pairs} disagree, {total_wide} effect structs whose x64 layout differs from the console's, {total_over} views bigger than the stack object they look at")
    text = "\n".join(lines)
    if args.out:
        Path(args.out).write_text(text)
    print(f"total: {total_pairs} views, {bad_pairs} disagree, {total_wide} effect structs whose x64 layout differs from the console's, {total_over} views bigger than the stack object they look at")
    return 0


if __name__ == "__main__":
    sys.exit(main())
