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

Linux (--platform linux, the default on Linux; docs/linux.md "Making a Linux release"):

  package.py --build-dir <build dir> --out <folder> [--dol <main.dol>] [--disc <image>] [--no-pdb] [--tar] [--appimage]
             [--version <text>] [--replace]

  The tree: yugioh_fk (debug info moved out, RUNPATH rewritten to $ORIGIN/lib), lib/ with the shared libraries it needs that
  the build made (zlib-ng's libz.so.1), initial_pipeline_cache.db, THIRD_PARTY_NOTICES.txt, README.txt (dist/README-linux.txt),
  online-connect.md (LF line ends) and yugioh_fk.debug (the debug info, linked by .gnu_debuglink; --no-pdb leaves it out).
  Fails like the Windows package: on a needed library that is neither shipped nor a part of every Linux desktop (glibc, the GCC
  runtime), on a shipped library or a library of the link line without a notices entry, on any other file, on a content-scan hit.
  --tar writes yugioh_fk-<version>-linux-x86_64.tar.gz next to the folder (the tree under a folder of the same name);
  --appimage writes yugioh_fk-<version>-x86_64.AppImage from the same tree (AppRun, a .desktop file, a placeholder icon), with
  appimagetool and the AppImage runtime downloaded at the pinned versions into --tools-dir (default ~/.cache/yugioh_fk-release-tools)
  and checked by SHA-256. The version defaults to the build's own (port_version.h, `git describe`).
"""
import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
import zlib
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


# ---- Linux (docs/linux.md "Making a Linux release") ------------------------------------------------------------------------
ELF_EXE = "yugioh_fk"
LIB_DIR = "lib"
RUNPATH = "$ORIGIN/lib"
DEBUG_FILE = "yugioh_fk.debug"
LINUX_README = "README-linux.txt"
# Parts of every Linux desktop: glibc and the GCC runtime. Not shipped (glibc must never be; the minimum version is in linux.md).
LINUX_SYSTEM = {"libc.so.6", "libm.so.6", "libdl.so.2", "libpthread.so.0", "librt.so.1", "ld-linux-x86-64.so.2", "libgcc_s.so.1",
                "libstdc++.so.6"}
# Libraries on the link line of yugioh_fk (build.ninja, Linux) -> the notices entry that covers them, as LINK_RULES. On Linux Dawn,
# SDL3, nod and libpng are static archives inside yugioh_fk; zlib-ng is the one shared library the build makes (lib/libz.so.1).
LINUX_LINK_RULES = [
    (r"(^|/)lib(decomp_\w+|port_\w+)\.a$", None),
    (r"(^|/)libaurora_\w+\.a$", "aurora"),
    (r"(^|/)libabsl_\w+\.a$", "abseil"),
    (r"(^|/)libxxhash\.a$", "xxhash"),
    (r"(^|/)libsqlite3\.a$", "sqlite"),
    (r"(^|/)libzstd\.a$", "zstd"),
    (r"(^|/)libimgui(_backends)?\.a$", "imgui"),
    (r"(^|/)libfreetype\.a$", "freetype"),
    (r"(^|/)libfmt\.a$", "fmt"),
    (r"(^|/)libTracyClient\.a$", "tracy"),
    (r"(^|/)libz\.so(\.[\d.]+)?$", "zlib-ng"),
    (r"(^|/)libpng16\.a$", "libpng"),
    (r"(^|/)libwebgpu_dawn\.a$", "dawn"),
    (r"(^|/)libSDL3\.a$", "sdl3"),
    (r"(^|/)libnod\.a$", "nod"),
    (r"(^|/)libenet\.a$", "enet"),
    (r"(^|/)libmonocypher\.a$", "monocypher"),
    (r"(^|/)libminiupnpc\.a$", "miniupnpc"),
    (r"^-l(c|m|dl|pthread|rt|stdc\+\+|gcc|gcc_s|atomic)$", "system"),
]
# appimagetool and the AppImage runtime it puts in front of the image, pinned (sha256 as GitHub lists them for the release assets).
# The runtime is the static type 2 runtime: the player's machine needs no libfuse2 (FUSE 3, or none with --appimage-extract-and-run).
APPIMAGETOOL = ("appimagetool-1.9.1-x86_64.AppImage",
                "https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage",
                "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0")
APPIMAGE_RUNTIME = ("runtime-20251108-x86_64",
                    "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64",
                    "2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d")
# The AppImage's data folder: next to the .AppImage file, so that saves, settings, mods and caches stay when an update replaces
# only the .AppImage; a --data-dir or PORT_DATA_DIR of the player's own (or a launcher's) wins; a folder that cannot be written
# leaves the game's per-user folder.
APPRUN = """#!/bin/sh
# AppRun of the yugioh_fk AppImage (tools/package.py). The image itself is read-only, so everything the game writes goes to
# one folder: --data-dir <folder of the .AppImage>/yugioh_fk-data, unless the command line names its own --data-dir, the
# environment has PORT_DATA_DIR, or that folder cannot be written (then the game uses its per-user folder).
HERE="$(dirname "$(readlink -f "$0")")"
for arg in "$@"; do
  case "$arg" in --data-dir) exec "$HERE/yugioh_fk" "$@" ;; esac
done
if [ -n "$APPIMAGE" ] && [ -z "$PORT_DATA_DIR" ]; then
  DATA="$(dirname "$APPIMAGE")/yugioh_fk-data"
  if mkdir -p "$DATA" 2>/dev/null && [ -w "$DATA" ]; then
    exec "$HERE/yugioh_fk" --data-dir "$DATA" "$@"
  fi
fi
exec "$HERE/yugioh_fk" "$@"
"""
DESKTOP = """[Desktop Entry]
Type=Application
Name=Yu-Gi-Oh! The Falsebound Kingdom
Comment=Native PC version of the GameCube game (needs your own disc image)
Exec=yugioh_fk
Icon=yugioh_fk
Terminal=false
Categories=Game;StrategyGame;
"""


def elf_dynamic(path: Path) -> dict:
    """NEEDED, SONAME and RUNPATH/RPATH of a 64-bit little-endian ELF file; runpath = (string, file offset) or None."""
    d = path.read_bytes()
    if d[:4] != b"\x7fELF" or d[4] != 2 or d[5] != 1:
        raise SystemExit(f"package: {path}: not a 64-bit little-endian ELF file")
    phoff, = struct.unpack_from("<Q", d, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", d, 0x36)
    loads, dyn = [], None
    for i in range(phnum):
        p_type, _, p_offset, p_vaddr, _, p_filesz, _, _ = struct.unpack_from("<IIQQQQQQ", d, phoff + i * phentsize)
        if p_type == 1:
            loads.append((p_vaddr, p_offset, p_filesz))
        elif p_type == 2:
            dyn = (p_offset, p_offset + p_filesz)
    if dyn is None:
        return {"needed": [], "soname": None, "runpath": None}
    entries, o = [], dyn[0]
    while o + 16 <= dyn[1]:
        tag, val = struct.unpack_from("<qQ", d, o)
        if tag == 0:
            break
        entries.append((tag, val))
        o += 16

    def file_off(va):
        for v, off, size in loads:
            if v <= va < v + size:
                return va - v + off
        raise SystemExit(f"package: {path}: address {va:#x} outside the loaded segments")

    strtab = file_off(next(v for t, v in entries if t == 5))   # DT_STRTAB

    def cstr(v):
        return d[strtab + v:d.index(b"\0", strtab + v)].decode()

    paths = [(cstr(v), strtab + v) for t, v in entries if t in (15, 29)]   # DT_RPATH, DT_RUNPATH
    if len(paths) > 1:
        raise SystemExit(f"package: {path}: more than one RPATH/RUNPATH entry")
    return {"needed": [cstr(v) for t, v in entries if t == 1], "soname": next((cstr(v) for t, v in entries if t == 14), None),
            "runpath": paths[0] if paths else None}


def readelf_view(path: Path) -> list[str]:
    """readelf's dynamic section, dynamic symbols and version sections, to compare a file before and after an edit."""
    out = subprocess.run(["readelf", "-W", "-d", "--dyn-syms", "-V", str(path)], capture_output=True, text=True, check=True).stdout
    return [line for line in out.splitlines() if "(RUNPATH)" not in line and "(RPATH)" not in line and not line.startswith("File:")]


def set_runpath(path: Path, new: str) -> None:
    """Rewrites the RUNPATH string in place (the new one must not be longer; the rest is NUL-filled). readelf checks that nothing
    else changed in the dynamic section, the dynamic symbols or the version tables (a name sharing the string's tail would)."""
    info = elf_dynamic(path)
    if info["runpath"] is None:
        raise SystemExit(f"package: {path} has no RUNPATH (the build links the lib/ libraries through one)")
    old, at = info["runpath"]
    if len(new) > len(old):
        raise SystemExit(f"package: {path}: RUNPATH {old!r} is shorter than {new!r}")
    before = readelf_view(path)
    with open(path, "r+b") as f:
        f.seek(at)
        f.write(new.encode() + b"\0" * (len(old) - len(new)))
    if elf_dynamic(path)["runpath"][0] != new or readelf_view(path) != before:
        raise SystemExit(f"package: rewriting the RUNPATH of {path} changed more than the RUNPATH")


def shipped_libs(build: Path) -> tuple[list[Path], list[str]]:
    """The shared libraries yugioh_fk needs from the build (found through its build RUNPATH, recursively), and the system ones."""
    ship, system, todo, errors = {}, set(), [build / ELF_EXE], []
    inside = str(build.resolve())
    while todo:
        f = todo.pop()
        info = elf_dynamic(f)
        dirs = [Path(p.replace("$ORIGIN", str(f.parent))) for p in (info["runpath"][0].split(":") if info["runpath"] else [])]
        for name in info["needed"]:
            if name in LINUX_SYSTEM:
                system.add(name)
                continue
            found = next((dd / name for dd in dirs if (dd / name).is_file() and str(dd.resolve()).startswith(inside)), None)
            if found is None:
                errors.append(f"{f.name} needs {name}, which the build did not make and is not a part of every Linux desktop")
            elif name not in ship:
                ship[name] = found
                todo.append(found.resolve())
    if errors:
        raise SystemExit("package: " + "\n         ".join(errors))
    return [ship[n] for n in sorted(ship)], sorted(system)


def linux_link_libraries(build: Path) -> list[str]:
    """The LINK_LIBRARIES of yugioh_fk in build.ninja: archives, shared libraries and -l names (linker options left out)."""
    lines = (build / "build.ninja").read_text(encoding="utf-8", errors="replace").splitlines()
    for i, line in enumerate(lines):
        if line.startswith(f"build {ELF_EXE}:"):
            for follow in lines[i + 1:]:
                if not follow.startswith("  "):
                    break
                m = re.match(r"\s+LINK_LIBRARIES = (.*)", follow)
                if m:
                    toks = [t for t in m.group(1).replace("\\", "/").split() if not t.startswith("-Wl,")]
                    return [t for t in toks if t.startswith("-l") or re.search(r"\.(a|so)(\.[\d.]+)?$", t)]
    raise SystemExit(f"package: no link line for {ELF_EXE} in {build / 'build.ninja'}")


def check_linux_notices(libs: list[str], link: list[str]) -> list[str]:
    entries = notices_entries((DIST / "THIRD_PARTY_NOTICES.txt").read_text(encoding="utf-8"))
    errors = []
    for lib in libs:
        if not any(re.search(rf"(^|[ ,(/]){re.escape(lib)}($|[ ,);])", where) for where in entries.values()):
            errors.append(f"{LIB_DIR}/{lib} is shipped but no notices entry names it in its 'In:' line")
    for lib in link:
        for pattern, eid in LINUX_LINK_RULES:
            if re.search(pattern, lib):
                if eid not in (None, "system") and eid not in entries:
                    errors.append(f"{lib} is linked; its notices entry [{eid}] is missing")
                break
        else:
            errors.append(f"{lib} is linked but unknown to package.py (add a LINUX_LINK_RULES line and a notices entry)")
    return errors


def build_version(build: Path) -> str:
    """The version the build compiled in (port_version.h, written by gen_version.py), else `git describe` of this repository."""
    for header in build.rglob("port_version.h"):
        m = re.search(r'PORT_VERSION_STRING "([^"]*)"', header.read_text(encoding="utf-8", errors="replace"))
        if m and m.group(1) != "unknown":
            return m.group(1)
    try:
        return subprocess.check_output(["git", "-C", str(PORT), "describe", "--tags", "--always", "--dirty"], text=True).strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def fetch_pinned(tools: Path, spec: tuple[str, str, str]) -> Path:
    """A pinned download into the tools folder, checked by SHA-256 (downloaded once)."""
    name, url, sha = spec
    dst = tools / name
    if not dst.is_file() or hashlib.sha256(dst.read_bytes()).hexdigest() != sha:
        tools.mkdir(parents=True, exist_ok=True)
        print(f"package: downloading {url}")
        with urllib.request.urlopen(url, timeout=120) as r:
            data = r.read()
        if hashlib.sha256(data).hexdigest() != sha:
            raise SystemExit(f"package: {url}: SHA-256 {hashlib.sha256(data).hexdigest()} is not the pinned {sha}")
        dst.write_bytes(data)
    dst.chmod(0o755)
    return dst


def placeholder_icon(size: int = 256) -> bytes:
    """A plain PNG icon (the project has no artwork of its own, and nothing from the game may ship): a dark square, a gold frame
    and a gold diamond."""
    rows = []
    c, frame = (size - 1) / 2, size // 16
    for y in range(size):
        row = bytearray([0])
        for x in range(size):
            edge = min(x, y, size - 1 - x, size - 1 - y)
            gold = frame <= edge < frame + size // 40 or abs(x - c) + abs(y - c) <= size * 0.28
            row += bytes((0xC9, 0xA2, 0x27) if gold else (0x1D, 0x2B, 0x45))
        rows.append(bytes(row))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))


def write_tar(tree: Path, files: list[str], archive: Path, top: str) -> None:
    """A tar.gz of the tree under the folder `top`, with plain owners and modes (0755 for folders, the program and the libraries)."""
    def norm(ti):
        ti.uid = ti.gid = 0
        ti.uname = ti.gname = ""
        ti.mode = 0o755 if ti.isdir() or ti.name.endswith(f"/{ELF_EXE}") or f"/{LIB_DIR}/" in ti.name else 0o644
        return ti
    with tarfile.open(archive, "w:gz", compresslevel=9, format=tarfile.PAX_FORMAT) as t:
        t.add(tree, arcname=top, recursive=False, filter=norm)
        for sub in sorted({str(Path(n).parent) for n in files if Path(n).parent != Path(".")}):
            t.add(tree / sub, arcname=f"{top}/{sub}", recursive=False, filter=norm)
        for name in files:
            t.add(tree / name, arcname=f"{top}/{name}", filter=norm)


def write_appimage(tree: Path, files: list[str], out: Path, tools: Path) -> None:
    """The AppImage of the tree: AppDir = the tree + AppRun + yugioh_fk.desktop + yugioh_fk.png (also .DirIcon)."""
    tool, runtime = fetch_pinned(tools, APPIMAGETOOL), fetch_pinned(tools, APPIMAGE_RUNTIME)
    # appimagetool is an AppImage itself: run from a copy extracted once next to it (no FUSE needed, nothing left in /tmp).
    extracted = tools / (tool.name + ".d")
    if not (extracted / "AppRun").is_file():
        shutil.rmtree(extracted, ignore_errors=True)
        with tempfile.TemporaryDirectory(prefix="fbk_tool_", dir=tools) as tmp:
            subprocess.run([str(tool), "--appimage-extract"], cwd=tmp, check=True, capture_output=True)
            (Path(tmp) / "squashfs-root").rename(extracted)
    with tempfile.TemporaryDirectory(prefix="fbk_appdir_") as tmp:
        appdir = Path(tmp) / "yugioh_fk.AppDir"
        appdir.mkdir()
        for name in files:
            (appdir / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(tree / name, appdir / name)
        (appdir / "AppRun").write_text(APPRUN, encoding="utf-8", newline="\n")
        (appdir / "AppRun").chmod(0o755)
        (appdir / "yugioh_fk.desktop").write_text(DESKTOP, encoding="utf-8", newline="\n")
        (appdir / "yugioh_fk.png").write_bytes(placeholder_icon())
        os.symlink("yugioh_fk.png", appdir / ".DirIcon")
        env = dict(os.environ, ARCH="x86_64")
        r = subprocess.run([str(extracted / "AppRun"), "--no-appstream", "--runtime-file", str(runtime), str(appdir), str(out)], env=env,
                           capture_output=True, text=True)
        if r.returncode != 0 or not out.is_file():
            raise SystemExit(f"package: appimagetool failed (exit {r.returncode}):\n{(r.stdout + r.stderr)[-3000:]}")
    out.chmod(0o755)


def package_linux(args) -> int:
    build, out = args.build_dir.resolve(), args.out.resolve()
    if not (build / ELF_EXE).is_file():
        raise SystemExit(f"package: {build / ELF_EXE} not found (build the yugioh_fk target first)")
    if not (build / SEED).is_file():
        raise SystemExit(f"package: {build / SEED} not found (build the pipeline_seed target, part of the default build)")
    if not args.dol.is_file():
        raise SystemExit(f"package: {args.dol} not found: the content scan needs the disc's main.dol (--dol)")
    for tool in ("objcopy", "readelf"):
        if shutil.which(tool) is None:
            raise SystemExit(f"package: {tool} (binutils) is needed on PATH")

    libs, system = shipped_libs(build)
    errors = check_linux_notices([p.name for p in libs], linux_link_libraries(build))
    if errors:
        print("package: the notices do not cover the release:\n  " + "\n  ".join(errors), file=sys.stderr)
        return 1

    if out.exists() and any(out.iterdir()):
        if not args.replace:
            raise SystemExit(f"package: {out} is not empty (--replace deletes an earlier release folder)")
        if not (out / ELF_EXE).is_file() or not (out / "README.txt").is_file():
            raise SystemExit(f"package: {out} does not look like a release folder; not deleting it")
        shutil.rmtree(out)
    out.mkdir(parents=True, exist_ok=True)

    # The program: RUNPATH $ORIGIN/lib (the build's points into its _deps), debug info moved to yugioh_fk.debug. The dynamic symbol
    # table stays (-rdynamic: the crash reporter's function names); `addr2line -e yugioh_fk.debug` names the rest.
    files = [ELF_EXE]
    shutil.copy2(build / ELF_EXE, out / ELF_EXE)
    set_runpath(out / ELF_EXE, RUNPATH)
    if args.pdb:
        subprocess.run(["objcopy", "--only-keep-debug", str(out / ELF_EXE), str(out / DEBUG_FILE)], check=True)
        subprocess.run(["objcopy", "--strip-debug", f"--add-gnu-debuglink={out / DEBUG_FILE}", str(out / ELF_EXE)], check=True)
    else:
        subprocess.run(["objcopy", "--strip-debug", str(out / ELF_EXE)], check=True)
    (out / LIB_DIR).mkdir()
    for lib in libs:
        shutil.copy2(lib.resolve(), out / LIB_DIR / lib.name)   # the real file under its soname (no symlinks in the tree)
        subprocess.run(["objcopy", "--strip-debug", str(out / LIB_DIR / lib.name)], check=True)
        if elf_dynamic(out / LIB_DIR / lib.name)["runpath"]:
            set_runpath(out / LIB_DIR / lib.name, "$ORIGIN")
        files.append(f"{LIB_DIR}/{lib.name}")
    shutil.copy2(build / SEED, out / SEED)
    files.append(SEED)
    texts = [(DIST / "THIRD_PARTY_NOTICES.txt", "THIRD_PARTY_NOTICES.txt"), (DIST / LINUX_README, "README.txt")]
    texts += [(PORT / "docs" / n, n) for n in PLAYER_DOCS]
    for src, name in texts:
        (out / name).write_bytes(src.read_text(encoding="utf-8").replace("\r\n", "\n").encode("utf-8"))
        files.append(name)
    if args.pdb:
        files.append(DEBUG_FILE)
    for name in files:
        (out / name).chmod(0o755 if name == ELF_EXE or name.startswith(LIB_DIR + "/") else 0o644)

    unexpected = sorted(str(p.relative_to(out)) for p in out.rglob("*")
                        if (p.is_file() and str(p.relative_to(out)) not in files) or (p.is_dir() and p != out / LIB_DIR))
    if unexpected:
        print(f"package: unexpected files in {out}: {unexpected}", file=sys.stderr)
        return 1

    # Content scan of the binaries, the libraries and the seed (the texts are the repository's own), as on Windows.
    scan = [sys.executable, str(HERE / "content_scan.py"), "--dol", str(args.dol)]
    with tempfile.TemporaryDirectory(prefix="fbk_pkg_") as tmp:
        if args.disc:
            dump = subprocess.run([str(build / ELF_EXE), "--dump-data", tmp, "--disc", str(args.disc)], capture_output=True, text=True)
            if dump.returncode != 0 or not (Path(tmp) / "host").is_dir():
                print(f"package: --dump-data failed (exit {dump.returncode}):\n{dump.stderr[-2000:]}", file=sys.stderr)
                return 1
            scan += ["--host-tables", str(Path(tmp) / "host")]
        result = subprocess.run(scan + [str(out / n) for n in files if n not in [t for _, t in texts]])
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
    print(f"  from the system: {', '.join(system)}")
    version = args.version or build_version(build)
    if args.tar:
        top = f"yugioh_fk-{version}-linux-x86_64"
        archive = out.parent / f"{top}.tar.gz"
        write_tar(out, files, archive, top)
        print(f"  {archive.stat().st_size:>12,}  {archive}")
    if args.appimage:
        image = out.parent / f"yugioh_fk-{version}-x86_64.AppImage"
        write_appimage(out, [n for n in files if n != DEBUG_FILE], image, args.tools_dir)
        print(f"  {image.stat().st_size:>12,}  {image}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build-dir", required=True, type=Path)
    ap.add_argument("--out", required=True, type=Path, help="release folder to create")
    ap.add_argument("--dol", type=Path, default=REPO / "orig/GYFEA4/sys/main.dol", help="the disc's main.dol for the content scan")
    ap.add_argument("--disc", type=Path, help="the disc image: also scan for the host-layout tables (--dump-data)")
    ap.add_argument("--no-pdb", dest="pdb", action="store_false", help="leave out yugioh_fk.pdb (Linux: yugioh_fk.debug) (default: included, for crash reports with symbols)")
    ap.add_argument("--zip", action="store_true", help="also write <out>.zip")
    ap.add_argument("--replace", action="store_true", help="delete an earlier release folder at --out first")
    ap.add_argument("--platform", choices=["windows", "linux"], default="linux" if sys.platform.startswith("linux") else "windows",
                    help="the build's platform (default: this one; each is packaged on its own system)")
    ap.add_argument("--tar", action="store_true", help="Linux: also write yugioh_fk-<version>-linux-x86_64.tar.gz next to the folder")
    ap.add_argument("--appimage", action="store_true", help="Linux: also write yugioh_fk-<version>-x86_64.AppImage next to the folder")
    ap.add_argument("--version", help="Linux: the version in the archive names (default: the build's own)")
    ap.add_argument("--tools-dir", type=Path, default=Path.home() / ".cache" / "yugioh_fk-release-tools",
                    help="Linux: where the pinned appimagetool and AppImage runtime are kept")
    args = ap.parse_args()
    if args.platform != ("linux" if sys.platform.startswith("linux") else "windows"):
        raise SystemExit(f"package: a {args.platform} release is made on {args.platform} (it runs the build's program)")
    if args.platform == "linux":
        if args.zip:
            raise SystemExit("package: --zip is for Windows; a Linux release is --tar and/or --appimage")
        return package_linux(args)
    if args.tar or args.appimage:
        raise SystemExit("package: --tar and --appimage are for Linux releases")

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
        archive = out.with_name(out.name + ".zip")  # not with_suffix: a version such as v0.1.0 puts dots in the name
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            for name in files:
                z.write(out / name, name)
        print(f"  {archive.stat().st_size:>12,}  {archive}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
