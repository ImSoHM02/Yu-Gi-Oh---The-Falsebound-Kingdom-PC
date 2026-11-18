#!/usr/bin/env python3
"""Pixel comparison of two folders of screenshots (frame_NNNNN.png): prints the number of differing pixels per frame.

    python tools/checks/compare_shots.py <dir A> <dir B> [<dir C> ...]    # each later folder against the first

Used for the "no mods behaves as before" checks: paced runs with a fixed PORT_SEED write the same frames, and the baseline and the
new build must agree to the pixel. Needs Pillow.
"""
import sys
from pathlib import Path

from PIL import Image, ImageChops


def diff_pixels(a: Path, b: Path) -> int:
    ia, ib = Image.open(a).convert("RGB"), Image.open(b).convert("RGB")
    if ia.size != ib.size:
        return -1
    d = ImageChops.difference(ia, ib).convert("L")
    return sum(1 for v in d.getdata() if v)


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    base = Path(sys.argv[1])
    bad = 0
    for other in sys.argv[2:]:
        o = Path(other)
        print(f"{o.name} against {base.name}:")
        for f in sorted(base.glob("*.png")):
            g = o / f.name
            if not g.exists():
                print(f"  {f.name}: missing")
                bad += 1
                continue
            n = diff_pixels(f, g)
            print(f"  {f.name}: {'identical' if n == 0 else ('size differs' if n < 0 else str(n) + ' pixels differ')}")
            bad += n != 0
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
