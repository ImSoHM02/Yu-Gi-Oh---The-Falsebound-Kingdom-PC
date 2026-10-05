#!/usr/bin/env python3
"""Census of the disc data the port has to load (read-only, never writes data).

  data_census.py --files <orig/GYFEA4/files> [--symbols config/GYFEA4/symbols.txt]

Sections:
  hsd    HSD archive headers inside Model/MONSTER.MRG and the other model MRGs
  rel    REL effect modules in effect/*_MODULE.MRG: count, code size, what they import from the DOL
"""
import argparse
import collections
import re
import struct
from pathlib import Path


def hsd_census(files: Path):
    print("== HSD archives (big-endian header: file_size, data_size, nb_reloc, nb_public, nb_extern)")
    mon = files / "Model/MONSTER.MRG"
    d = mon.read_bytes()
    n = len(d) // 0x80000
    relocs = pub = 0
    sizes = []
    for i in range(n):
        fs, ds, nr, npub, nex = struct.unpack(">5I", d[i * 0x80000:i * 0x80000 + 20])
        relocs += nr
        pub += npub
        sizes.append(fs)
        assert nex == 0
    print(f"MONSTER.MRG: {n} records of 0x80000, file_size {min(sizes)}..{max(sizes)} bytes, "
          f"{relocs} relocations total ({relocs // n} per archive), {pub} public symbols (1 per archive)")
    print(f"  64-bit widening cost: {relocs * 4 / 1e6:.1f} MB extra for all models if every pointer slot grows by 4 bytes")


def load_syms(path: Path):
    syms = {}
    for line in path.read_text().splitlines():
        m = re.match(r"(\S+) = \.(\w+):0x([0-9A-F]+);", line)
        if m:
            syms[int(m.group(3), 16)] = (m.group(1), m.group(2))
    return syms


def rel_census(files: Path, syms):
    print("\n== REL effect modules")
    nmod = 0
    text_total = 0
    imports = collections.Counter()
    types = collections.Counter()
    opc = collections.Counter()
    words = 0
    for name in ("B_MODULE.MRG", "Z_MODULE.MRG"):
        d = (files / "effect" / name).read_bytes()
        found = 0
        for off in range(0, len(d) - 0x50, 0x8000):
            (mid, nxt, prv, ns, sio, no, nsz, ver, bss, relo, imp, impsz) = struct.unpack(">12I", d[off:off + 48])
            if not (ver in (1, 2, 3) and 3 <= ns <= 24 and nxt == 0 and prv == 0 and 0x40 <= sio <= 0x80 and mid < 0x1000):
                continue
            found += 1
            for s in range(ns):
                o, ln = struct.unpack(">II", d[off + sio + s * 8:off + sio + s * 8 + 8])
                if o & 1 and ln:
                    text_total += ln
                    t = d[off + (o & ~3):off + (o & ~3) + ln]
                    for i in range(0, ln - 3, 4):
                        opc[struct.unpack(">I", t[i:i + 4])[0] >> 26] += 1
                        words += 1
            for j in range(impsz // 8):
                imid, ro = struct.unpack(">II", d[off + imp + j * 8:off + imp + j * 8 + 8])
                if imid != 0:
                    continue
                p = off + ro
                while True:
                    _o, t, _sec, add = struct.unpack(">HBBI", d[p:p + 8])
                    p += 8
                    if t == 203:
                        break
                    if t in (201, 202):
                        continue
                    types[t] += 1
                    imports[add] += 1
        print(f"{name}: {found} modules")
        nmod += found
    print(f"total {nmod} modules, {text_total} bytes of PPC .text ({text_total / nmod / 1024:.1f} KB average)")
    print(f"DOL imports: {len(imports)} distinct targets, {sum(imports.values())} references, relocation types {dict(types)} (10 = R_PPC_REL24, a direct call)")
    if syms:
        kinds = collections.Counter()
        for a in imports:
            if 0x80005BA0 <= a < 0x800301B0 or 0x8008F5A8 <= a < 0x800D7F68:
                kinds["game code"] += 1
            elif 0x80063C10 <= a < 0x8008F5A8:
                kinds["HSD"] += 1
            elif a in syms and syms[a][1] == "text":
                kinds["SDK/MSL/runtime"] += 1
            else:
                kinds["other"] += 1
        print("  by owner:", dict(kinds))
        for a, c in imports.most_common(12):
            print(f"    {a:08X} {c:6d} {syms.get(a, ('?',))[0]}")
    ps = sum(opc[k] for k in (4, 56, 57, 60, 61))
    fp = sum(opc[k] for k in (59, 63, 48, 49, 50, 51, 52, 53, 54, 55))
    print(f"instruction words {words}: paired-single/psq {ps} ({100 * ps / words:.1f}%), scalar FP {fp} ({100 * fp / words:.1f}%)")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--files", required=True)
    ap.add_argument("--symbols")
    a = ap.parse_args()
    files = Path(a.files)
    hsd_census(files)
    rel_census(files, load_syms(Path(a.symbols)) if a.symbols else None)
