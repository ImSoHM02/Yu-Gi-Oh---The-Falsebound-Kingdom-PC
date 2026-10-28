#!/usr/bin/env python3
"""Generate the PC build of the decompiled effect modules (run by port/CMakeLists.txt at configure time).

  gen_effect_modules.py --root <decomp root> --out <gen dir> [--list]

A module `src/effect/<m>.c` (b = slot of B_MODULE.MRG = kind 0, z = Z_MODULE.MRG = kind 1; e = kind 2 has no
archive on the disc) is *complete* when every function it lists is defined in C, so it can run on the host:
  - every `@text` marker line that stands for a function with no include (`/* @text 0x.. fx_trail_init_b020 (size 0x..) */`,
    the module's own functions and `_unresolved`) is followed by a definition of that name somewhere in the
    module's expanded source (a function body, or `#define FXTI_NAME <name>` of the trail-init template);
  - `_prolog`, `_epilog` and `_unresolved` are defined.
Same rule as `tools/module_bodies.py --status` ("none 0"), checked against it on 2026-10-10 (104 modules), but it needs
no disc, so the module list follows the sources whenever CMake reconfigures.

Writes into <out>:
  effect/<m>.c            wrapper: the three entry points renamed (the sources keep the retail names `_prolog`,
                          `_epilog`, `_unresolved`, see include/effect/effect.h), the module source included, and
                          `fxmod_<m>_work_size` = sizeof of the work type that `_unresolved` takes
  effect_modules_gen.c    the (kind, id) -> {prolog, epilog, entry} table (port/src/effect_modules.h)
  effect_modules.cmake    the list of wrapper files for CMake (`PORT_EFFECT_WRAPPERS`)

Also checks the handle rule of the PC build: every store into a prim link slot in the effect sources is `NULL`
(the module libraries compile with -Wno-int-conversion because `GfxPrim.next` is a 32-bit handle on the PC,
port/docs/prim-handles.md; a real pointer stored there would be truncated without a diagnostic).
"""
import argparse
import re
import sys
from pathlib import Path

PEND = re.compile(r"^/\* @text 0x[0-9A-Fa-f]+ (\S+) \(size 0x[0-9A-Fa-f]+\) \*/\s*$", re.M)
INCLUDE = re.compile(r'#\s*include\s+"([^"]+)"')
MODULE_NAME = re.compile(r"^([bze])(\d{3})\.c$")
KINDS = {"b": 0, "z": 1, "e": 2}
EXPORTS = ("_prolog", "_epilog", "_unresolved")


def expand(path: Path, src: Path, inc: Path, depth: int = 0, seen=None) -> str:
    text = path.read_text(errors="replace")
    out = [text]
    if depth < 6:
        for name in INCLUDE.findall(text):
            for cand in (path.parent / name, src / name, inc / name):
                if cand.is_file():
                    out.append(expand(cand, src, inc, depth + 1))
                    break
    return "\n".join(out)


def strip_comments(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def defines(name: str, text: str) -> bool:
    if re.search(r"\b" + re.escape(name) + r"\s*\([^;{)]*\)\s*\{", text):
        return True
    # the macro-templated bodies (lib/trail/fx_trail_init.inc) get their name from `#define FXTI_NAME <name>`
    return re.search(r"#\s*define\s+FXTI_NAME\s+" + re.escape(name) + r"\b", text) is not None


def analyse(path: Path, src: Path, inc: Path):
    """Returns (complete, expanded text without comments, reason when not complete)."""
    raw = path.read_text(errors="replace")
    full = expand(path, src, inc)
    body = strip_comments(full)
    for name in PEND.findall(raw):
        if not defines(name, body):
            return False, body, f"{name} has no C"
    for name in EXPORTS:
        if not defines(name, body):
            return False, body, f"{name} is not defined"
    return True, body, ""


def work_type(body: str):
    """The struct that the module's `_unresolved` takes as its first parameter (None when it is a void*)."""
    m = re.search(r"\b_unresolved\s*\(\s*(?:const\s+)?(?:struct\s+)?([A-Za-z_]\w*)\s*\*\s*([A-Za-z_]\w*)", body)
    if not m:
        return None
    if m.group(1) not in ("void", "u8", "char"):
        return m.group(1)
    # A byte-pointer parameter (kept for matching, e.g. b059/b143): the work type is the one it is cast to.
    rest = body[m.end():]
    plain = ("void", "u8", "char", "s8", "u16", "s16", "u32", "s32")
    c = re.search(r"\(\s*(?:struct\s+)?([A-Za-z_]\w*)\s*\*\s*\)\s*" + re.escape(m.group(2)) + r"\b", rest)
    if c and c.group(1) not in plain:
        return c.group(1)
    # A void* parameter copied into a typed local without a cast (b131): `T* w = arg;` or `w = arg;` with `T* w;` declared.
    d = re.search(r"(?:struct\s+)?([A-Za-z_]\w*)\s*\*\s*[A-Za-z_]\w*\s*=\s*" + re.escape(m.group(2)) + r"\s*;", rest)
    if d and d.group(1) not in plain:
        return d.group(1)
    a = re.search(r"\b([A-Za-z_]\w*)\s*=\s*" + re.escape(m.group(2)) + r"\s*;", rest)
    if a:
        t = re.search(r"(?:struct\s+)?([A-Za-z_]\w*)\s*\*\s*" + re.escape(a.group(1)) + r"\s*[;,=]", rest)
        if t and t.group(1) not in plain:
            return t.group(1)
    return None


def check_handles(src_root: Path):
    """Every store into a prim link slot is NULL (see the module docstring). Returns offending lines."""
    bad = []
    pat = re.compile(r"(?:\.|->)hdr\.next\s*=\s*([^;]+);|(?:\.|->)next\s*=\s*([^;]+);")
    for p in sorted(src_root.rglob("*")):
        if p.suffix not in (".c", ".inc"):
            continue
        for n, line in enumerate(p.read_text(errors="replace").splitlines(), 1):
            for m in pat.finditer(line):
                rhs = (m.group(1) or m.group(2)).strip()
                if rhs not in ("NULL", "0"):
                    bad.append(f"{p}:{n}: {line.strip()}")
    return bad


def check_ptr32_stores(include_root: Path, src_root: Path):
    """A pointer stored into a 32-bit pointer member (FX_P32 in fxlib.h) has to point into the module's work area (the port keeps
    the work areas below 4 GB); anything else would be truncated without a diagnostic. The members are found in fxlib.h; every
    store `x->member = rhs;` in the effect sources must have a right-hand side of the form `w->...` (a part of the work struct)."""
    names = set()
    for hdr in (include_root / "effect" / "lib").glob("*.h"):
        for m in re.finditer(r"FX_P32\s+(\w+)\s*;", hdr.read_text(errors="replace")):
            names.add(m.group(1))
    bad = []
    if not names:
        return ["no FX_P32 members found in include/effect/lib: the check is stale"]
    pat = re.compile(r"(?:\.|->)(" + "|".join(sorted(names)) + r")\s*=\s*([^;=]+);")
    for p in sorted(src_root.rglob("*")):
        if p.suffix not in (".c", ".inc"):
            continue
        for n, line in enumerate(p.read_text(errors="replace").splitlines(), 1):
            for m in pat.finditer(line):
                rhs = m.group(2).strip()
                if not re.fullmatch(r"w->[A-Za-z_][\w\.\[\]]*", rhs):
                    bad.append(f"{p}:{n}: {line.strip()}")
    return bad


def write_if_changed(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_file() and path.read_text() == text:
        return
    path.write_text(text)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", required=True, help="decomp root")
    ap.add_argument("--out", help="generated directory")
    ap.add_argument("--list", action="store_true", help="print the complete modules and exit")
    args = ap.parse_args()

    root = Path(args.root)
    eff = root / "src" / "effect"
    src = root / "src"
    inc = root / "include"

    mods = []  # (name, kind, id, wtype)
    incomplete = []
    for p in sorted(eff.glob("*.c")):
        m = MODULE_NAME.match(p.name)
        if not m:
            continue
        ok, body, why = analyse(p, src, inc)
        if ok:
            mods.append((p.stem, KINDS[m.group(1)], int(m.group(2)), work_type(body)))
        else:
            incomplete.append((p.stem, why))

    if args.list:
        print(" ".join(n for n, _, _, _ in mods))
        print(f"{len(mods)} complete, {len(incomplete)} not", file=sys.stderr)
        return 0
    if not args.out:
        ap.error("--out is required")

    bad = check_handles(eff)
    if bad:
        sys.stderr.write("gen_effect_modules: a store into a prim link slot is not NULL (it would be truncated):\n")
        sys.stderr.write("\n".join(bad[:20]) + "\n")
        return 1

    bad = check_ptr32_stores(inc, eff)
    if bad:
        sys.stderr.write("gen_effect_modules: a pointer stored into a 32-bit member does not point into the work area (it would be truncated):\n")
        sys.stderr.write("\n".join(bad[:20]) + "\n")
        return 1

    out = Path(args.out)
    wrappers = []
    for name, kind, ident, wtype in mods:
        text = ["/* Generated by port/tools/gen_effect_modules.py: effect module %s with its entry points renamed. */" % name]
        for e in EXPORTS:
            text.append(f"#define {e} fxmod_{name}{e}")
        text.append(f'#include "effect/{name}.c"')
        for e in EXPORTS:
            text.append(f"#undef {e}")
        if wtype:
            text.append(f"const unsigned fxmod_{name}_work_size = sizeof({wtype});")
        else:
            text.append(f"const unsigned fxmod_{name}_work_size = 0; /* the entry takes an untyped work area */")
        text.append("")
        path = out / "effect" / f"{name}.c"
        write_if_changed(path, "\n".join(text))
        wrappers.append(path)

    tab = ["/* Generated by port/tools/gen_effect_modules.py: the table of the effect modules that are complete in C. */",
           '#include "effect_modules.h"', ""]
    for name, _, _, _ in mods:
        tab.append(f"void fxmod_{name}_prolog(void);")
        tab.append(f"void fxmod_{name}_epilog(void);")
        tab.append(f"int fxmod_{name}_unresolved(void* work, int cmd);")
        tab.append(f"extern const unsigned fxmod_{name}_work_size;")
    tab.append("")
    tab.append("const PortEffectModule port_effect_module_table[] = {")
    for name, kind, ident, _ in mods:
        tab.append(f'    {{ "{name}", {kind}, {ident}, fxmod_{name}_prolog, fxmod_{name}_epilog, '
                   f"(int (*)(void*, int))fxmod_{name}_unresolved, &fxmod_{name}_work_size }},")
    tab.append("};")
    tab.append(f"const int port_effect_module_count = {len(mods)};")
    tab.append("")
    write_if_changed(out / "effect_modules_gen.c", "\n".join(tab))

    # compile-time check that the effect types have their console sizes (see port/include/port_effect_prelude.h)
    sizes = []
    size_headers = []
    for hdr in sorted((inc / "effect" / "lib").glob("*.h")):
        found = re.findall(r"\}\s*([A-Za-z_]\w*);\s*/\*\s*size\s+(0x[0-9A-Fa-f]+)", hdr.read_text(errors="replace"))
        sizes.extend(found)
        if found:
            size_headers.append(hdr.name)
    # family headers that only their own modules include (not fxlib.h) are included here too, so every checked type is declared
    lay = ["/* Generated by port/tools/gen_effect_modules.py: the effect types keep their console layout on the host. */",
           "#include <effect/lib/fxlib.h>"] + [f"#include <effect/lib/{h}>" for h in size_headers] + ["",
           '_Static_assert(sizeof(GameTexBuf*) == 4, "texture pointers of effect structs are 4 bytes (port_effect_prelude.h)");',
           '_Static_assert(sizeof(u8* FX_P32) == 4, "FX_P32 pointers are 4 bytes (fxlib.h)");']
    for name, size in sizes:
        lay.append(f'_Static_assert(sizeof({name}) == {size}, "{name} has its console size");')
    lay.append("")
    layout_c = out / "effect_layout_asserts.c"
    write_if_changed(layout_c, "\n".join(lay))

    # probes of the library's own helpers, compiled with the effect flags, for the self test (port_selftest_effects.c): the numbers
    # they give on the host must be the console's (fx_sqrtf lost its prototype once and returned infinity: docs/effects.md, "The aim")
    probe = ["/* Generated by port/tools/gen_effect_modules.py: probes of the effect library's helpers for the self test. */",
             "#include <effect/effect.h>", "#include <effect/lib/fxlib.h>", '#include "effect_modules.h"', "",
             "float port_fx_probe_sqrtf(float x)", "{", "    return fx_sqrtf(x);", "}", "",
             "void port_fx_probe_aim(const float a[3], const float b[3], int* rx, int* ry)", "{",
             "    FxWaveCtl ctl;", "    Vec va;", "    Vec vb;", "",
             "    va.x = a[0];", "    va.y = a[1];", "    va.z = a[2];", "    vb.x = b[0];", "    vb.y = b[1];", "    vb.z = b[2];",
             "    fx_beam_aim(&ctl, &va, &vb);", "    *rx = ctl.rx;", "    *ry = ctl.ry;", "}", ""]
    probe_c = out / "effect_probe_gen.c"
    write_if_changed(probe_c, "\n".join(probe))

    cm = ["# Generated by port/tools/gen_effect_modules.py", "set(PORT_EFFECT_WRAPPERS"]
    cm += [f'  "{w.as_posix()}"' for w in wrappers + [layout_c, probe_c]]
    cm.append(")")
    cm.append(f"set(PORT_EFFECT_COUNT {len(mods)})")
    cm.append("")
    write_if_changed(out / "effect_modules.cmake", "\n".join(cm))

    sys.stderr.write(f"gen_effect_modules: {len(mods)} complete modules, {len(incomplete)} not\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
