#!/usr/bin/env python3
"""Capture the MSVC developer environment (vcvarsall) as a dict.

Used by the port's helper scripts so they run from a plain shell without
opening a "Developer Command Prompt". Nothing is installed or modified.
"""
import os
import subprocess
import sys
from pathlib import Path

CANDIDATES = [
    r"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat",
    r"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat",
    r"C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvarsall.bat",
]


def find_vcvarsall() -> str:
    override = os.environ.get("VCVARSALL")
    if override:
        return override
    for c in CANDIDATES:
        if Path(c).exists():
            return c
    raise SystemExit("vcvarsall.bat not found; set VCVARSALL")


def msvc_env(arch: str = "x64") -> dict:
    """arch: 'x64' or 'x86'."""
    bat = find_vcvarsall()
    env = dict(os.environ)
    inst = r"C:\Program Files (x86)\Microsoft Visual Studio\Installer"
    env["PATH"] = env.get("PATH", "") + os.pathsep + inst
    out = subprocess.run(
        f'cmd /c ""{bat}" {arch} >nul && set"',
        capture_output=True, text=True, shell=True, env=env,
    ).stdout
    result = {}
    for line in out.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            result[k] = v
    if "INCLUDE" not in result:
        raise SystemExit(f"vcvarsall {arch} failed")
    return result


if __name__ == "__main__":
    e = msvc_env(sys.argv[1] if len(sys.argv) > 1 else "x64")
    print(e["INCLUDE"])
