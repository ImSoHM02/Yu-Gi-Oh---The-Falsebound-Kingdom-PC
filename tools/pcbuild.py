#!/usr/bin/env python3
"""Configure, build and census the PC port from a plain shell.

  pcbuild.py configure [extra cmake args]    cmake -S <this repository> -B <build dir> ...
  pcbuild.py build [target] [extra args]     cmake --build <build dir> (default target: all)
  pcbuild.py census                          tools/link_census.py on the build dir
  pcbuild.py run <cmd> [args]                any command inside the MSVC environment

The build directory defaults to C:/Users/<you>/AppData/Local/Temp/ps/fbk64 (short on purpose: Aurora's
abseil/Dawn object paths overflow MAX_PATH below a long project root); override with --build-dir
or PORT_BUILD_DIR. Aurora is downloaded at the commit pinned in cmake/AuroraPin.cmake; --aurora or PORT_AURORA_DIR
uses a local checkout instead (a warning when its HEAD is not the pin; --aurora "" goes back to the pin). The build reads no game
file: the program takes every game table, the text, the font and the cut-scenes from the disc image at
start (docs/dol-data.md). Nothing is installed: the MSVC environment is captured from vcvarsall.bat
(tools/vcenv.py).

On Linux (docs/linux.md) the same commands use clang and clang++ from PATH (or $CC/$CXX) and no MSVC environment; the
build directory defaults to ~/fbk-linux/build.

The decomp sources come from the decomp/ submodule (`git submodule update --init`); --decomp or PORT_DECOMP_DIR points the
configure step at another decomp checkout (the CMake cache variable PORT_DECOMP_DIR).
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from vcenv import msvc_env  # noqa: E402

PORT_DIR = HERE.parent
CLANG_CL = r"C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang-cl.exe"


def default_build_dir() -> str:
    if os.name != "nt":
        return os.environ.get("PORT_BUILD_DIR", str(Path.home() / "fbk-linux/build"))
    local = os.environ.get("LOCALAPPDATA", str(Path.home() / "AppData/Local"))
    return os.environ.get("PORT_BUILD_DIR", str(Path(local) / "Temp/ps/fbk64"))


def aurora_pin() -> str:
    """The pinned Aurora commit (cmake/AuroraPin.cmake)."""
    text = (PORT_DIR / "cmake" / "AuroraPin.cmake").read_text(encoding="utf-8")
    m = re.search(r'set\(PORT_AURORA_COMMIT "([0-9a-f]{40})"\)', text)
    if not m:
        raise SystemExit("cmake/AuroraPin.cmake: no PORT_AURORA_COMMIT")
    return m.group(1)


def check_aurora_checkout(path: str) -> None:
    """Warn when a local Aurora checkout is not at the pinned commit (CMake checks it again)."""
    pin = aurora_pin()
    try:
        head = subprocess.run(["git", "-C", path, "rev-parse", "HEAD"], capture_output=True, text=True, check=True).stdout.strip()
        dirty = subprocess.run(["git", "-C", path, "status", "--porcelain", "--untracked-files=no"],
                               capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        print(f"pcbuild: warning: cannot read the git HEAD of {path}; the pin is {pin}", file=sys.stderr)
        return
    if head != pin:
        print(f"pcbuild: warning: Aurora checkout {path} is at {head}, the pin is {pin} (cmake/AuroraPin.cmake); "
              "release builds use the pin (configure without --aurora)", file=sys.stderr)
    elif dirty:
        print(f"pcbuild: warning: Aurora checkout {path} is at the pin but has local changes", file=sys.stderr)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build-dir", default=default_build_dir())
    ap.add_argument("--aurora", default=os.environ.get("PORT_AURORA_DIR"))
    ap.add_argument("--decomp", default=os.environ.get("PORT_DECOMP_DIR"), help="decomp checkout (default: the decomp/ submodule)")
    ap.add_argument("--dol", help=argparse.SUPPRESS)  # no longer used (2026-10-29: the build reads no main.dol); accepted and ignored
    ap.add_argument("action", choices=["configure", "build", "census", "run"])
    ap.add_argument("rest", nargs=argparse.REMAINDER)
    args = ap.parse_args()

    if os.name == "nt":
        env = msvc_env("x64")
        cc = cxx = CLANG_CL
    else:
        env = dict(os.environ)
        cc, cxx = env.get("CC", "clang"), env.get("CXX", "clang++")
    build = Path(args.build_dir)

    if args.action == "configure":
        cmd = ["cmake", "-S", str(PORT_DIR), "-B", str(build), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
               f"-DCMAKE_C_COMPILER={cc}", f"-DCMAKE_CXX_COMPILER={cxx}"]
        if args.aurora is not None:
            if args.aurora:
                check_aurora_checkout(args.aurora)
            cmd.append(f"-DPORT_AURORA_DIR={args.aurora}")   # "" clears a checkout kept in an existing build's cache
        decomp = Path(args.decomp) if args.decomp else PORT_DIR / "decomp"
        if not (decomp / "src" / "game" / "main.c").exists():
            raise SystemExit(f"pcbuild: no decomp sources in {decomp}: run `git submodule update --init` "
                             "(or pass --decomp / set PORT_DECOMP_DIR)")
        if args.decomp:
            cmd.append(f"-DPORT_DECOMP_DIR={decomp.resolve()}")
        cmd += args.rest
    elif args.action == "build":
        cmd = ["cmake", "--build", str(build)]
        if args.rest:
            cmd += ["--target", args.rest[0], *args.rest[1:]]
    elif args.action == "census":
        cmd = [sys.executable, str(HERE / "link_census.py"), str(build), *args.rest]
    else:
        cmd = args.rest
    return subprocess.call(cmd, env=env)


if __name__ == "__main__":
    sys.exit(main())
