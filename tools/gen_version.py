#!/usr/bin/env python3
"""Writes port_version.h with the output of `git describe` (the About page of the settings menu shows it).

  gen_version.py <out header> <repository root>

Runs at every build (a CMake custom target) and rewrites the header only when the text changes, so an unchanged
version does not recompile the menu. Without git or outside a repository the version is "unknown".
"""
import subprocess
import sys
from pathlib import Path


def describe(root: str) -> str:
    try:
        out = subprocess.check_output(["git", "-C", root, "describe", "--tags", "--always", "--dirty"],
                                      text=True, stderr=subprocess.DEVNULL, timeout=20)
        return out.strip() or "unknown"
    except Exception:
        return "unknown"


def main() -> int:
    out = Path(sys.argv[1])
    text = f'#define PORT_VERSION_STRING "{describe(sys.argv[2])}"\n'
    out.parent.mkdir(parents=True, exist_ok=True)
    if not out.exists() or out.read_text() != text:
        out.write_text(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
