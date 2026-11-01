#!/usr/bin/env python3
"""Content scan of a PC release: does any file carry game data from the disc's main.dol? (docs/dol-data.md, "Content scan")

    content_scan.py --dol <main.dol> [--host-tables <dir>] [--list] <release folder or files...>

Looks for every run of 32 or more bytes in the given files (a folder: yugioh_fk.exe, every .dll and every file under fonts/ and data/
next to it) that equals bytes of main.dol's initialised data sections (extab, extabindex, .ctors, .dtors, .rodata, .data, .sdata,
.sdata2), in four forms:

  be      the bytes as they are in main.dol (big-endian; texts, the font, the event scripts, byte tables);
  sw16    every halfword byte-swapped (u16 tables such as the text bank, in host order);
  sw32    every word byte-swapped (u32 and f32 tables, pointers);
  host    the tables in the port's host layout (MonsterDef, ArenaDef, ...): the `<table>.bin` files that
          `yugioh_fk --dump-data <dir> --disc <image>` writes to `<dir>/host/`, given with --host-tables.

Runs made only of one or two repeated byte values, or of a pattern with a period of at most 4 bytes, are trivial and skipped (zero
fill, 0xFF fill, `00 00 00 01` repeated). Each hit is reported with its main.dol address, the symbol of config/GYFEA4/symbols.txt
that holds it and the decomp unit of config/GYFEA4/splits.txt, and classified:

  CONTENT   inside a game table, the text bank, the font, the event scripts or the skill card names: a bug in a release
  code      anything else (a unit's own constants, strings, float literals, jump tables, SDK and library data): expected

Exit status 1 when a CONTENT hit is found. The tool reads main.dol and the release files only; it writes nothing (game content is
never printed: only addresses, sizes and names).
"""
import argparse
import bisect
import re
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from port_paths import DECOMP_ROOT, PORT_ROOT  # noqa: E402
REPO = DECOMP_ROOT
MIN_RUN = 32
KEY = 16  # index window; with the files scanned every KEY bytes, any run of 2 * KEY - 1 bytes or more is found

# Game content of main.dol (the ranges src/port_dol_data.c reads, plus the event scripts and the skill card names).
CONTENT = [
    (0x800ECAA0, 0x800ECAA0 + 0x4ADC, "text bank: message starts"),
    (0x800F157C, 0x800F157C + 0x57940, "text bank: glyph codes"),
    (0x80148EBC, 0x80148EBC + 0x10084, "font"),
    (0x80159118, 0x8015B230, "missions, debug duels, start units (card_data.c)"),
    (0x8015B230, 0x80179210, "card tables: arenas, stages, monsters, marshals, growth, skills, skill names, card numbers"),
    (0x8017AF80, 0x8017AF80 + 0x68 + 0x60D0, "event scripts"),
    (0x801810B8, 0x801810B8 + 51 * 4, "event script ids"),
]
HOST_TABLES = {  # host table file -> main.dol address of the table (for the report)
    "monster": 0x80175540, "card_number": 0x80179092, "marshal": 0x80177F9E, "skill": 0x801788BE, "growth": 0x801782A0,
    "exp": 0x801781D8, "marshal_growth": 0x80178750, "affinity": 0x8017876E, "affinity_thresholds": 0x801788B8,
    "arena": 0x8015B230, "stage": 0x80167170, "mission": 0x80159118, "start_unit": 0x8015B000, "debug_duel": 0x8015AE80,
    "text": 0x800ECAA0, "font": 0x80148EBC, "skill_names": 0x80178FDC,
}


def parse_dol(data):
    offs = struct.unpack(">18I", data[0:0x48])
    addrs = struct.unpack(">18I", data[0x48:0x90])
    sizes = struct.unpack(">18I", data[0x90:0xD8])
    return [(offs[i], addrs[i], sizes[i]) for i in range(7, 18) if sizes[i]]  # 7..17: the data sections


SYM_RE = re.compile(r"^(\S+)\s*=\s*(\.?\w+):0x([0-9A-Fa-f]+);\s*//(.*)$")
SIZE_RE = re.compile(r"\bsize:0x([0-9A-Fa-f]+)")


def read_symbols(path):
    out = []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        m = SYM_RE.match(line)
        if m and "type:function" not in m.group(4):
            sm = SIZE_RE.search(m.group(4))
            out.append((int(m.group(3), 16), int(sm.group(1), 16) if sm else 0, m.group(1)))
    out.sort()
    return out


def read_splits(path):
    out, unit = [], None
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line and not line[0].isspace() and line.endswith(":") and line != "Sections:":
            unit = line[:-1]
        m = re.match(r"\s+(\S+)\s+start:0x([0-9A-Fa-f]+)\s+end:0x([0-9A-Fa-f]+)", line)
        if m and unit:
            out.append((int(m.group(2), 16), int(m.group(3), 16), unit))
    out.sort()
    return out


def symbol_at(symbols, starts, addr):
    i = bisect.bisect_right(starts, addr) - 1
    while i >= 0:
        a, size, name = symbols[i]
        if a <= addr < a + max(size, 1):
            return name if a == addr else f"{name}+0x{addr - a:X}"
        if a + size <= addr and size:
            break
        i -= 1
    i = bisect.bisect_right(starts, addr) - 1
    return f"(after {symbols[i][2]})" if i >= 0 else "?"


def unit_at(splits, addr):
    for a, b, unit in splits:
        if a <= addr < b:
            return unit
    return "(no unit)"


def swap(data, width):
    n = len(data) // width * width
    return _swap_fast(data[:n], "H" if width == 2 else "I")


def _swap_fast(data, fmt):
    count = len(data) // struct.calcsize(fmt)
    return struct.pack("<%d%s" % (count, fmt), *struct.unpack(">%d%s" % (count, fmt), data))


def trivial(b):
    """Too little information to be anyone's content: few distinct bytes, mostly one byte, a short period, or a counting
    sequence of bytes, halfwords or words (ASCII tables, UTF-16 strings of the alphabet, index tables)."""
    counts = {}
    for x in b:
        counts[x] = counts.get(x, 0) + 1
    if len(counts) < 4 or len(b) - max(counts.values()) < 8:
        return True
    for p in (1, 2, 3, 4):
        if b[p:] == b[:-p]:
            return True
    for w, f in ((1, "B"), (2, "H"), (4, "I")):
        for phase in range(w):
            n = (len(b) - phase) // w
            if n < 4:
                continue
            for e in "<>":
                v = struct.unpack(e + str(n) + f, b[phase:phase + n * w])
                d = v[1] - v[0]
                if all(v[i + 1] - v[i] == d for i in range(n - 1)):
                    return True
    return False


class Needles:
    """Every KEY-byte window of every needle, for lookup at the files' KEY-aligned offsets."""

    def __init__(self):
        self.items = []  # (form, data, addr_of(offset))
        self.index = {}

    def add(self, form, data, addr_of):
        nid = len(self.items)
        self.items.append((form, data, addr_of))
        idx = self.index
        for o in range(0, len(data) - KEY + 1):
            k = data[o:o + KEY]
            v = idx.get(k)
            if v is None:
                if not trivial(k):
                    idx[k] = [(nid, o)]
            elif len(v) < 16:
                v.append((nid, o))


def scan_file(path, needles, min_run):
    data = path.read_bytes()
    hits = []
    covered = 0
    idx = needles.index
    for p in range(0, len(data) - KEY + 1, KEY):
        if p < covered:
            continue
        cands = idx.get(data[p:p + KEY])
        if not cands:
            continue
        best = None
        for nid, o in cands:
            nd = needles.items[nid][1]
            s, t = 0, KEY
            while p - s > 0 and o - s > 0 and data[p - s - 1] == nd[o - s - 1]:
                s += 1
            while p + t < len(data) and o + t < len(nd) and data[p + t] == nd[o + t]:
                t += 1
            if best is None or s + t > best[2]:
                best = (p - s, o - s, s + t, nid)
        fpos, npos, n, nid = best
        if n >= min_run and not trivial(data[fpos:fpos + n]):
            hits.append((fpos, n, nid, npos))
            covered = fpos + n
    return hits


def default_files(folder):
    files = [folder / "yugioh_fk.exe"] if (folder / "yugioh_fk.exe").is_file() else []
    files += sorted(folder.glob("*.dll"))
    for sub in ("fonts", "data"):
        if (folder / sub).is_dir():
            files += sorted(p for p in (folder / sub).rglob("*") if p.is_file())
    return files


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dol", type=Path, required=True, help="the disc's main.dol (retail)")
    ap.add_argument("--host-tables", type=Path, help="the host/ folder of `yugioh_fk --dump-data <dir> --disc <image>`")
    ap.add_argument("--symbols", type=Path, default=REPO / "config/GYFEA4/symbols.txt")
    ap.add_argument("--splits", type=Path, default=REPO / "config/GYFEA4/splits.txt")
    ap.add_argument("--min-run", type=int, default=MIN_RUN)
    ap.add_argument("--list", action="store_true", help="list every hit (default: CONTENT hits and a summary of the code hits)")
    ap.add_argument("paths", nargs="+", type=Path)
    args = ap.parse_args()

    dol = args.dol.read_bytes()
    symbols = read_symbols(args.symbols)
    starts = [s[0] for s in symbols]
    splits = read_splits(args.splits)
    needles = Needles()
    for off, addr, size in parse_dol(dol):
        sec = dol[off:off + size]
        needles.add("be", sec, lambda o, a=addr: a + o)
        needles.add("sw16", swap(sec, 2), lambda o, a=addr: a + o)
        needles.add("sw32", swap(sec, 4), lambda o, a=addr: a + o)
    if args.host_tables:
        for f in sorted(args.host_tables.glob("*.bin")):
            base = HOST_TABLES.get(f.stem)
            if base is None:
                continue
            raw = f.read_bytes()
            needles.add("host:" + f.stem, raw, lambda o, a=base: a)  # host layouts are not 1:1: report the table's address

    files = []
    for p in args.paths:
        files += default_files(p) if p.is_dir() else [p]
    total_content = 0
    for path in files:
        hits = scan_file(path, needles, args.min_run)
        content, code = [], {}
        for fpos, n, nid, npos in hits:
            form, _, addr_of = needles.items[nid]
            addr = addr_of(npos)
            end = addr + (1 if form.startswith("host:") else n)
            what = next((w for a, b, w in CONTENT if addr < b and a < end), None)
            row = (fpos, n, form, addr, symbol_at(symbols, starts, addr), unit_at(splits, addr), what)
            if what:
                content.append(row)
            else:
                code.setdefault(row[5], []).append(row)
        ncode = sum(len(v) for v in code.values())
        bcode = sum(r[1] for v in code.values() for r in v)
        bcont = sum(r[1] for r in content)
        print(f"{path}: {len(hits)} hit(s); CONTENT {len(content)} ({bcont} bytes), code {ncode} ({bcode} bytes)")
        for r in content:
            print(f"  CONTENT file+0x{r[0]:X} {r[1]} bytes {r[2]:<7} 0x{r[3]:08X} {r[4]} [{r[5]}] {r[6]}")
        for unit in sorted(code, key=lambda u: -sum(r[1] for r in code[u])):
            rows = code[unit]
            print(f"  code {unit}: {len(rows)} hit(s), {sum(r[1] for r in rows)} bytes, largest {max(r[1] for r in rows)}")
            if args.list:
                for r in rows:
                    print(f"      file+0x{r[0]:X} {r[1]} bytes {r[2]:<7} 0x{r[3]:08X} {r[4]}")
        total_content += len(content)
    print(f"total: {total_content} CONTENT hit(s) in {len(files)} file(s)")
    return 1 if total_content else 0


if __name__ == "__main__":
    sys.exit(main())
