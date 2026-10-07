#!/usr/bin/env python3
"""Build-time extractor: game data tables that the decomp declares but does not define.

The decomp keeps these tables as dtk-extracted data (assembly in the original build, no C source).
The PC build needs them as C objects of the types the game code declares, in host byte order. This
tool reads them out of the user's own `main.dol` and writes one generated C file into the build
directory. Nothing it writes is game-independent content: the output must never be committed.

  extract_dol_data.py --dol <main.dol> --out <dol_data_gen.c>
                      [--root <repo root>] [--symbols <symbols.txt>] [--table <dol_data.toml>]

Inputs
  * the DOL, checked against the known SHA-1 of the USA release (GYFEA4) before anything is read;
  * config/GYFEA4/symbols.txt: address and size of each symbol (`name = .rodata:0xADDR; // size:0xN`);
  * port/tools/dol_data.toml: which symbols to extract and their element type. The type is checked
    against the `extern <type> <name>[];` declaration in the decomp sources the entry lists, so a
    change of the decomp's declaration is noticed instead of silently producing a wrong table.

Byte order: the DOL is big-endian. Each element is byte-swapped once, here, according to its
declared type (user decision 2026-10-07: typed swap at load/build, no accessors in game code).
Byte arrays (`u8`/`s8`) are copied as they are, which is what the event script reader expects.

To add a table: add a `[[symbol]]` entry to dol_data.toml (optional `size = <bytes>` overrides the length
from symbols.txt, for a table that is the head of a larger run of data). A symbol that is not in .data/.rodata of
the DOL (e.g. .bss) is rejected.
"""
import argparse
import hashlib
import re
import struct
import sys
from pathlib import Path

try:
    import tomllib
except ModuleNotFoundError:  # Python < 3.11
    tomllib = None

# SHA-1 of the USA release, GYFEA4 (config/GYFEA4/build.sha1 is the rebuilt DOL; this is the same file).
EXPECTED_SHA1 = "1fad2150196a99221f9f52bf748eb25b17076825"

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]

# type name -> (struct format char, size, is_float)
TYPES = {
    "u8": ("B", 1), "s8": ("b", 1),
    "u16": ("H", 2), "s16": ("h", 2),
    "u32": ("I", 4), "s32": ("i", 4),
    "f32": ("f", 4), "f64": ("d", 8),
}
PER_LINE = {1: 24, 2: 16, 4: 8, 8: 4}


class ExtractError(Exception):
    pass


# ---------------------------------------------------------------------------
# DOL
# ---------------------------------------------------------------------------
def parse_dol(data: bytes):
    """Return the list of (file offset, load address, size) of the non-empty sections."""
    if len(data) < 0x100:
        raise ExtractError("file is too small to be a DOL")
    offsets = struct.unpack(">18I", data[0x00:0x48])
    addrs = struct.unpack(">18I", data[0x48:0x90])
    sizes = struct.unpack(">18I", data[0x90:0xD8])
    sections = []
    for off, addr, size in zip(offsets, addrs, sizes):
        if size == 0:
            continue
        if off + size > len(data):
            raise ExtractError("DOL section runs past the end of the file (truncated file?)")
        sections.append((off, addr, size))
    return sections


def read_range(data: bytes, sections, addr: int, size: int) -> bytes:
    for off, base, sz in sections:
        if base <= addr and addr + size <= base + sz:
            start = off + (addr - base)
            return data[start:start + size]
    raise ExtractError(f"address range 0x{addr:08X}..0x{addr + size:08X} is not inside one initialised "
                       f"section of the DOL (a .bss symbol, or a wrong address/size)")


# ---------------------------------------------------------------------------
# symbols.txt and the decomp's extern declarations
# ---------------------------------------------------------------------------
SYMBOL_RE = re.compile(r"^(\S+)\s*=\s*(\.\w+):0x([0-9A-Fa-f]+);\s*//(.*)$")
SIZE_RE = re.compile(r"\bsize:0x([0-9A-Fa-f]+)")


def read_symbols(path: Path):
    """name -> (section, address, size or None)"""
    out = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        m = SYMBOL_RE.match(line)
        if not m:
            continue
        sm = SIZE_RE.search(m.group(4))
        out[m.group(1)] = (m.group(2), int(m.group(3), 16), int(sm.group(1), 16) if sm else None)
    return out


def declared_type(root: Path, name: str, files):
    """Element type of `extern <type> name[]` in the given decomp sources; error if absent/inconsistent."""
    pat = re.compile(r"\bextern\s+(?:const\s+)?(\w+)\s+" + re.escape(name) + r"\s*\[[^\]]*\]\s*;")
    found = {}
    for f in files:
        text = (root / f).read_text(encoding="utf-8", errors="replace")
        for m in pat.finditer(text):
            found[f] = m.group(1)
    if not found:
        raise ExtractError(f"{name}: no `extern <type> {name}[];` declaration in {', '.join(files)}")
    types = set(found.values())
    if len(types) != 1:
        raise ExtractError(f"{name}: declarations disagree: {found}")
    return types.pop()


# ---------------------------------------------------------------------------
# C output
# ---------------------------------------------------------------------------
def format_value(v, typ: str) -> str:
    if typ in ("f32", "f64"):
        if v != v:
            raise ExtractError("NaN in a float table")
        if v in (float("inf"), float("-inf")):
            return "(1.0f/0.0f)" if v > 0 else "(-1.0f/0.0f)"
        s = float(v).hex()  # C99 hex float literal, exact
        return s + ("f" if typ == "f32" else "")
    if typ in ("s8", "s16", "s32"):
        return str(v) if v != -(1 << (8 * TYPES[typ][1] - 1)) else f"({v + 1}-1)"
    return f"0x{v:X}"


def swap_elements(raw: bytes, typ: str):
    fmt, size = TYPES[typ]
    if len(raw) % size:
        raise ExtractError(f"size 0x{len(raw):X} is not a multiple of {typ} ({size} bytes)")
    n = len(raw) // size
    # The DOL is big-endian: unpack as such, i.e. swap once, here.
    return struct.unpack(">" + str(n) + fmt, raw)


def emit_symbol(name: str, section: str, addr: int, raw: bytes, typ: str) -> str:
    values = swap_elements(raw, typ)
    size = TYPES[typ][1]
    per_line = PER_LINE[size]
    lines = [f"/* {name}: {section} 0x{addr:08X}, 0x{len(raw):X} bytes, {typ}[{len(values)}] */",
             f"{typ} {name}[{len(values)}] = {{"]
    for i in range(0, len(values), per_line):
        lines.append("    " + ", ".join(format_value(v, typ) for v in values[i:i + per_line]) + ",")
    lines.append("};")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
def load_table(path: Path):
    if tomllib is None:
        raise ExtractError("Python 3.11+ is needed (tomllib)")
    with open(path, "rb") as f:
        return tomllib.load(f).get("symbol", [])


def extract(dol_path: Path, root: Path, symbols_path: Path, table_path: Path, out_path: Path,
            verify_sha1: bool = True) -> int:
    if not dol_path.is_file():
        raise ExtractError(f"main.dol not found at {dol_path}.\n"
                           f"Place your own GYFEA4 (USA) main.dol there (it is extracted from your disc, "
                           f"`orig/GYFEA4/sys/main.dol`) or pass --dol / -DPORT_DOL=<path>.")
    data = dol_path.read_bytes()
    if verify_sha1:
        digest = hashlib.sha1(data).hexdigest()
        if digest != EXPECTED_SHA1:
            raise ExtractError(f"{dol_path} has SHA-1 {digest}, expected {EXPECTED_SHA1} (Yu-Gi-Oh! The "
                               f"Falsebound Kingdom, USA, GYFEA4). The port reads data at fixed addresses "
                               f"and only supports that exact main.dol.")
    sections = parse_dol(data)
    symbols = read_symbols(symbols_path)
    entries = load_table(table_path)

    chunks = []
    summary = []
    for e in entries:
        name = e["name"]
        typ = e["type"]
        if typ not in TYPES:
            raise ExtractError(f"{name}: unsupported element type {typ!r} (supported: {', '.join(TYPES)})")
        if name not in symbols:
            raise ExtractError(f"{name}: not in {symbols_path}")
        section, addr, size = symbols[name]
        if "size" in e:
            # The table is the head of a larger run of data (a TPL whose pointers lead to image data that
            # symbols.txt lists as separate objects): extract the whole run under this one name.
            size = int(e["size"])
        if size is None:
            raise ExtractError(f"{name}: symbols.txt has no size for it")
        decl = declared_type(root, name, e.get("declared_in", []))
        if decl != typ:
            raise ExtractError(f"{name}: dol_data.toml says {typ} but the decomp declares {decl}")
        raw = read_range(data, sections, addr, size)
        chunks.append(emit_symbol(name, section, addr, raw, typ))
        summary.append(f"{name} {typ}[{size // TYPES[typ][1]}] @0x{addr:08X}")

    header = (
        "/*\n"
        " * GENERATED by port/tools/extract_dol_data.py from the user's own main.dol (SHA-1 "
        f"{EXPECTED_SHA1}).\n"
        " * This is game content: it must never be committed or distributed.\n"
        " * One definition per data symbol the decomp declares but does not define; every element is\n"
        " * byte-swapped to host order once, here, according to its declared type.\n"
        " */\n"
        "#include <dolphin/types.h>\n\n"
    )
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(header + "\n\n".join(chunks) + "\n", encoding="utf-8", newline="\n")
    print(f"extract_dol_data: wrote {out_path} ({len(entries)} symbols: " + "; ".join(summary) + ")")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dol", type=Path, default=REPO / "orig/GYFEA4/sys/main.dol")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--root", type=Path, default=REPO, help="decomp source root (for the extern declarations)")
    ap.add_argument("--symbols", type=Path, default=None, help="default: <root>/config/GYFEA4/symbols.txt")
    ap.add_argument("--table", type=Path, default=HERE / "dol_data.toml")
    args = ap.parse_args()
    try:
        return extract(args.dol, args.root, args.symbols or args.root / "config/GYFEA4/symbols.txt",
                       args.table, args.out)
    except ExtractError as e:
        print(f"extract_dol_data: error: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
