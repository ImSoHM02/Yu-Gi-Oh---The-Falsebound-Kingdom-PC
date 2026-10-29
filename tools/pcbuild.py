#!/usr/bin/env python3
"""Configure, build and census the PC port from a plain shell.

  pcbuild.py configure [extra cmake args]    cmake -S port -B <build dir> ...
  pcbuild.py build [target] [extra args]     cmake --build <build dir> (default target: all)
  pcbuild.py census                          tools/link_census.py on the build dir
  pcbuild.py run <cmd> [args]                any command inside the MSVC environment

The build directory defaults to C:/Users/<you>/AppData/Local/Temp/ps/fbk64 (short on purpose: Aurora's
abseil/Dawn object paths overflow MAX_PATH below a long project root); override with --build-dir
or PORT_BUILD_DIR. The Aurora checkout comes from --aurora or PORT_AURORA_DIR. The build reads no game
file: the program takes every game table, the text, the font and the cut-scenes from the disc image at
start (port/docs/dol-data.md). Nothing is installed: the MSVC environment is captured from vcvarsall.bat
(tools/vcenv.py).
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from vcenv import msvc_env  # noqa: E402

PORT_DIR = HERE.parent
CLANG_CL = r"C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang-cl.exe"


def default_build_dir() -> str:
    local = os.environ.get("LOCALAPPDATA", str(Path.home() / "AppData/Local"))
    return os.environ.get("PORT_BUILD_DIR", str(Path(local) / "Temp/ps/fbk64"))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build-dir", default=default_build_dir())
    ap.add_argument("--aurora", default=os.environ.get("PORT_AURORA_DIR"))
    ap.add_argument("--dol", help=argparse.SUPPRESS)  # no longer used (2026-10-29: the build reads no main.dol); accepted and ignored
    ap.add_argument("action", choices=["configure", "build", "census", "run"])
    ap.add_argument("rest", nargs=argparse.REMAINDER)
    args = ap.parse_args()

    env = msvc_env("x64")
    build = Path(args.build_dir)

    if args.action == "configure":
        if not args.aurora:
            raise SystemExit("pass --aurora <Aurora checkout> or set PORT_AURORA_DIR")
        cmd = ["cmake", "-S", str(PORT_DIR), "-B", str(build), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
               f"-DCMAKE_C_COMPILER={CLANG_CL}", f"-DCMAKE_CXX_COMPILER={CLANG_CL}",
               f"-DPORT_AURORA_DIR={args.aurora}"]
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
