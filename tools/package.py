#!/usr/bin/env python3
"""Make the release folder of the PC build (release blocker R6, docs/link-bringup.md "Making a release").

  package.py --build-dir <build dir> --out <folder> [--dol <main.dol>] [--disc <image>] [--no-pdb] [--zip] [--replace]

Copies exactly what a player needs and nothing else:

  yugioh_fk.exe, the DLLs it loads from its own folder (found from its import table, plus the two shader compiler DLLs
  Dawn loads at run time), initial_pipeline_cache.db (Aurora's starter pipeline cache, GX pipeline configurations only:
  docs/pipeline-seed.md), THIRD_PARTY_NOTICES.txt and README.txt (from dist/), online-connect.md (from docs/: the player
  help the Host panel names), and yugioh_fk.pdb (symbols for crash reports; --no-pdb leaves it out).

Fails (exit status 1, folder left for inspection) when
  * the program imports a DLL that is neither next to it nor a part of Windows or the Visual C++ runtime;
  * a shipped DLL, or a library on the program's link line (build.ninja), has no entry in dist/THIRD_PARTY_NOTICES.txt;
  * the content scan (tools/content_scan.py) finds game data from the disc in the folder (--dol: the disc's main.dol,
    default orig/GYFEA4/sys/main.dol of the checkout; --disc adds the host-layout tables `yugioh_fk --dump-data` writes,
    kept in a temporary folder that is deleted afterwards).
--zip also writes <folder>.zip (the folder's files at the top level of the archive).
"""
import argparse
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PORT = HERE.parent
sys.path.insert(0, str(HERE))
from port_paths import DECOMP_ROOT, PORT_ROOT  # noqa: E402
REPO = DECOMP_ROOT   # the decomp checkout (orig/ holds the disc's files)
DIST = PORT / "dist"
EXE = "yugioh_fk.exe"
SEED = "initial_pipeline_cache.db"  # built from data/pipeline_seed.txt by the pipeline_seed target (pipeline-seed.md)
# Player help from docs/ that the program itself names (the Host panel's UPnP failure line: "online-connect.md has the other
# ways"), shipped under the same name next to the exe, with Windows line ends like the two .txt files.
PLAYER_DOCS = ["online-connect.md"]

# DLLs Dawn opens with LoadLibrary (not in any import table). The D3D12 backend needs both: Aurora asks for DXC, and without them Dawn
# refuses the D3D12 device and the game ends up on Vulkan (link-bringup.md, "The shader compiler DLLs").
RUNTIME_LOADED = ["dxcompiler.dll", "dxil.dll"]
# Visual C++ runtime: installed by the "Microsoft Visual C++ Redistributable (x64)" (README.txt says so), not shipped.
VC_RUNTIME = {"vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "msvcp140_atomic_wait.dll", "msvcp140_1.dll",
              "msvcp140_2.dll", "concrt140.dll"}
# Parts of Windows the program and its DLLs import.
WINDOWS = {"kernel32.dll", "user32.dll", "gdi32.dll", "advapi32.dll", "shell32.dll", "ole32.dll", "oleaut32.dll", "imm32.dll",
           "winmm.dll", "dbghelp.dll", "dxgi.dll", "ntdll.dll", "setupapi.dll", "version.dll", "bcryptprimitives.dll",
           "comdlg32.dll", "winspool.drv", "secur32.dll", "ws2_32.dll", "d3d12.dll", "d3d11.dll", "dwmapi.dll", "uxtheme.dll",
           "hid.dll", "cfgmgr32.dll", "shlwapi.dll", "bcrypt.dll", "crypt32.dll", "wbemuuid.dll", "combase.dll",
           "iphlpapi.dll"}

# Libraries on the link line of yugioh_fk.exe -> the notices entry that covers them (None: the program's own code; "windows":
# an import library of Windows or a static part of the Microsoft toolchain).
LINK_RULES = [
    (r"(^|/)(decomp_\w+|port_\w+)\.lib$", None),
    (r"(^|/)aurora_\w+\.lib$", "aurora"),
    (r"(^|/)absl_\w+\.lib$", "abseil"),
    (r"(^|/)xxhash\.lib$", "xxhash"),
    (r"(^|/)sqlite3\.lib$", "sqlite"),
    (r"(^|/)zstd_static\.lib$", "zstd"),
    (r"(^|/)imgui(_backends)?\.lib$", "imgui"),
    (r"(^|/)freetype\.lib$", "freetype"),
    (r"(^|/)fmt\.lib$", "fmt"),
    (r"(^|/)TracyClient\.lib$", "tracy"),
    (r"(^|/)zlib\.lib$", "zlib-ng"),         # import library of zlib1.dll
    (r"(^|/)libpng16\.lib$", "libpng"),      # import library of libpng16.dll
    (r"(^|/)webgpu_dawn\.lib$", "dawn"),
    (r"(^|/)SDL3\.lib$", "sdl3"),
    (r"(^|/)nod\.lib$", "nod"),
    (r"(^|/)enet\.lib$", "enet"),
    (r"(^|/)monocypher\.lib$", "monocypher"),
    (r"(^|/)libminiupnpc\.lib$", "miniupnpc"),
    (r"^(kernel32|user32|gdi32|winspool|shell32|ole32|oleaut32|uuid|comdlg32|advapi32|winmm|dbghelp|dxgi|ntdll|secur32|ws2_32|"
     r"wbemuuid|comsuppw|imm32|setupapi|version|d3d12|d3d11|dwmapi|bcrypt|iphlpapi)\.lib$", "windows"),
]


def pe_imports(path: Path) -> list[str]:
    """DLL names of a PE file's import and delay-import tables."""
    d = path.read_bytes()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    if d[pe:pe + 4] != b"PE\0\0":
        raise SystemExit(f"{path}: not a PE file")
    nsec, = struct.unpack_from("<H", d, pe + 6)
    optsz, = struct.unpack_from("<H", d, pe + 20)
    opt = pe + 24
    ddir = opt + (112 if struct.unpack_from("<H", d, opt)[0] == 0x20B else 96)
    secs = [struct.unpack_from("<IIII", d, opt + optsz + i * 40 + 8) for i in range(nsec)]  # vsize, va, rawsize, raw

    def off(rva):
        for vsz, va, rawsz, raw in secs:
            if va <= rva < va + max(vsz, rawsz):
                return rva - va + raw
        raise ValueError(f"{path}: RVA {rva:#x} outside the sections")

    def cstr(o):
        return d[o:d.index(b"\0", o)].decode("ascii")

    names = []
    for idx, size, name_at in ((1, 20, 3), (13, 32, 1)):  # import directory, delay-import directory
        rva, _ = struct.unpack_from("<II", d, ddir + idx * 8)
        if not rva:
            continue
        o = off(rva)
        while any(struct.unpack_from(f"<{size // 4}I", d, o)):
            names.append(cstr(off(struct.unpack_from(f"<{size // 4}I", d, o)[name_at])))
            o += size
    return names


def shipped_dlls(build: Path) -> tuple[list[str], set[str]]:
    """The DLLs next to the program that it needs (imports, recursively, plus RUNTIME_LOADED), and the VC runtime DLLs used."""
    present = {p.name.lower(): p.name for p in build.glob("*.dll")}
    ship, vc, todo = {}, set(), [build / EXE] + [build / n for n in RUNTIME_LOADED]
    for n in RUNTIME_LOADED:
        if n.lower() not in present:
            raise SystemExit(f"package: {n} is missing from {build} (Dawn loads it at run time)")
    errors = []
    while todo:
        f = todo.pop()
        if f.name.lower() != EXE and f.name.lower() not in ship:
            ship[f.name.lower()] = f.name
        for imp in pe_imports(f):
            low = imp.lower()
            if low in present:
                if low not in ship:
                    todo.append(build / present[low])
            elif low in VC_RUNTIME:
                vc.add(low)
            elif low in WINDOWS or low.startswith(("api-ms-win-", "ext-ms-win-")):
                pass
            else:
                errors.append(f"{f.name} imports {imp}, which is not in the build folder and not a part of Windows")
    if errors:
        raise SystemExit("package: " + "\n         ".join(errors))
    return sorted(ship.values(), key=str.lower), vc


def link_libraries(build: Path) -> list[str]:
    """The LINK_LIBRARIES of yugioh_fk.exe in build.ninja."""
    lines = (build / "build.ninja").read_text(encoding="utf-8", errors="replace").splitlines()
    for i, line in enumerate(lines):
        if line.startswith(f"build {EXE}:"):
            for follow in lines[i + 1:]:
                if not follow.startswith("  "):
                    break
                m = re.match(r"\s+LINK_LIBRARIES = (.*)", follow)
                if m:
                    return [t.replace("\\", "/") for t in m.group(1).split() if t.lower().endswith(".lib")]
    raise SystemExit(f"package: no link line for {EXE} in {build / 'build.ninja'}")


def notices_entries(text: str) -> dict[str, str]:
    """Notices entry id -> its "In:" line."""
    lines, out = text.splitlines(), {}
    for i, line in enumerate(lines[:-2]):
        if line.startswith("=" * 40):
            m = re.match(r"\[([a-z0-9][a-z0-9.-]*)\] ", lines[i + 1])
            if m and lines[i + 2].startswith("In: "):
                out[m.group(1)] = lines[i + 2][4:]
    return out


def check_notices(dlls: list[str], libs: list[str]) -> list[str]:
    entries = notices_entries((DIST / "THIRD_PARTY_NOTICES.txt").read_text(encoding="utf-8"))
    errors = []
    for dll in dlls:
        if not any(re.search(rf"(^|[ ,(]){re.escape(dll)}($|[ ,)])", where, re.I) for where in entries.values()):
            errors.append(f"{dll} is shipped but no notices entry names it in its 'In:' line")
    for lib in libs:
        for pattern, eid in LINK_RULES:
            if re.search(pattern, lib, re.I):
                if eid not in (None, "windows") and eid not in entries:
                    errors.append(f"{lib} is linked; its notices entry [{eid}] is missing")
                break
        else:
            errors.append(f"{lib} is linked but unknown to package.py (add a LINK_RULES line and a notices entry)")
    return errors


def write_crlf(src: Path, dst: Path) -> None:
    dst.write_bytes(src.read_text(encoding="utf-8").replace("\r\n", "\n").replace("\n", "\r\n").encode("utf-8"))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build-dir", required=True, type=Path)
    ap.add_argument("--out", required=True, type=Path, help="release folder to create")
    ap.add_argument("--dol", type=Path, default=REPO / "orig/GYFEA4/sys/main.dol", help="the disc's main.dol for the content scan")
    ap.add_argument("--disc", type=Path, help="the disc image: also scan for the host-layout tables (--dump-data)")
    ap.add_argument("--no-pdb", dest="pdb", action="store_false", help="leave out yugioh_fk.pdb (default: included, for crash reports with symbols)")
    ap.add_argument("--zip", action="store_true", help="also write <out>.zip")
    ap.add_argument("--replace", action="store_true", help="delete an earlier release folder at --out first")
    args = ap.parse_args()

    build, out = args.build_dir.resolve(), args.out.resolve()
    if not (build / EXE).is_file():
        raise SystemExit(f"package: {build / EXE} not found (build the yugioh_fk target first)")
    if not (build / SEED).is_file():
        raise SystemExit(f"package: {build / SEED} not found (build the pipeline_seed target, part of the default build)")
    if not args.dol.is_file():
        raise SystemExit(f"package: {args.dol} not found: the content scan needs the disc's main.dol (--dol)")

    dlls, vc = shipped_dlls(build)
    errors = check_notices(dlls, link_libraries(build))
    if errors:
        print("package: the notices do not cover the release:\n  " + "\n  ".join(errors), file=sys.stderr)
        return 1

    if out.exists() and any(out.iterdir()):
        if not args.replace:
            raise SystemExit(f"package: {out} is not empty (--replace deletes an earlier release folder)")
        if not (out / EXE).is_file() or not (out / "README.txt").is_file():
            raise SystemExit(f"package: {out} does not look like a release folder; not deleting it")
        shutil.rmtree(out)
    out.mkdir(parents=True, exist_ok=True)

    files = [EXE, *dlls, SEED]
    for name in files:
        shutil.copy2(build / name, out / name)
    write_crlf(DIST / "THIRD_PARTY_NOTICES.txt", out / "THIRD_PARTY_NOTICES.txt")
    write_crlf(DIST / "README.txt", out / "README.txt")
    files += ["THIRD_PARTY_NOTICES.txt", "README.txt"]
    for name in PLAYER_DOCS:
        write_crlf(PORT / "docs" / name, out / name)
        files.append(name)
    if args.pdb:
        shutil.copy2(build / "yugioh_fk.pdb", out / "yugioh_fk.pdb")
        files.append("yugioh_fk.pdb")

    unexpected = sorted(p.name for p in out.iterdir() if p.name not in files)
    if unexpected:
        print(f"package: unexpected files in {out}: {unexpected}", file=sys.stderr)
        return 1

    # Content scan of the folder; with --disc also against the tables in host layout (written by the build's own exe into a
    # temporary folder, so that nothing runs inside the release folder).
    scan = [sys.executable, str(HERE / "content_scan.py"), "--dol", str(args.dol)]
    with tempfile.TemporaryDirectory(prefix="fbk_pkg_") as tmp:
        if args.disc:
            dump = subprocess.run([str(build / EXE), "--dump-data", tmp, "--disc", str(args.disc)], capture_output=True, text=True)
            if dump.returncode != 0 or not (Path(tmp) / "host").is_dir():
                print(f"package: --dump-data failed (exit {dump.returncode}):\n{dump.stderr[-2000:]}", file=sys.stderr)
                return 1
            scan += ["--host-tables", str(Path(tmp) / "host")]
        # the folder scan takes the exe, the DLLs, fonts/ and data/; the seed and the PDB are named
        result = subprocess.run(scan + [str(out), str(out / SEED)] + ([str(out / "yugioh_fk.pdb")] if args.pdb else []))
    if result.returncode != 0:
        print("package: the content scan found game data in the release folder", file=sys.stderr)
        return 1

    total = 0
    print(f"\n{out}:")
    for name in files:
        size = (out / name).stat().st_size
        total += size
        print(f"  {size:>12,}  {name}")
    print(f"  {total:>12,}  total ({len(files)} files)")
    if vc:
        print(f"  needs the Visual C++ Redistributable (x64) for: {', '.join(sorted(vc))}")
    if args.zip:
        archive = out.with_suffix(".zip")
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            for name in files:
                z.write(out / name, name)
        print(f"  {archive.stat().st_size:>12,}  {archive}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
