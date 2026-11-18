#!/usr/bin/env python3
"""Frame generation keeps presenting after one very long present (lane FLASH144, docs/frame-rate.md "Pacing").

    python tools/checks/framegen_stall_test.py --exe <build>/yugioh_fk.exe --disc <image> --work <scratch> [--stall-ms 700] [--pos X,Y]

Runs the program paced at 144 frames per second (PORT_DISPLAY_HZ=144 lifts the display's cap) for 600 ticks; at tick 200 one present
takes --stall-ms longer (PORT_FRAMEGEN_STALL, as when Aurora waits for a frame's pipelines to compile). Before the fix the estimate of a
present's cost stayed above a tick for good and every later present was left out: the picture froze (0 frames per second shown) while
the game ran on. Passes when the presents per tick after the stall are back to at least 3 (of 4.8). Windowed on monitor 2, muted, no
focus, every folder under --work; stops only the program it started.
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--disc", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--stall-ms", type=int, default=700)
    ap.add_argument("--pos", default="2080,100")
    a = ap.parse_args()
    work = Path(a.work)
    for d in ("card", "cache", "user"):
        (work / d).mkdir(parents=True, exist_ok=True)
    (work / "stall.ini").write_text("graphics.fps = 144\ngraphics.interpolation = true\ngraphics.vsync = false\n", encoding="utf-8")
    env = dict(os.environ)
    env.pop("PORT_TURBO", None)
    env.update({"PORT_WINDOW_POS": a.pos, "SDL_WINDOW_ACTIVATE_WHEN_SHOWN": "0", "SDL_WINDOW_ACTIVATE_WHEN_RAISED": "0",
                "PORT_CACHE_DIR": str(work / "cache"), "PORT_DATA_DIR": str(work / "user"), "PORT_NO_DIALOG": "1",
                "PORT_DISPLAY_HZ": "144", "PORT_FRAMEGEN_STALL": f"200:{a.stall_ms}"})
    log = work / "stall.log"
    cmd = [a.exe, "--windowed", "--mute", "--card-dir", str(work / "card"), "--settings", str(work / "stall.ini"), "--disc", a.disc,
           "--frames", "600", "--log-every", "50"]
    with open(log, "w", encoding="utf-8", errors="replace") as f:
        p = subprocess.Popen(cmd, stdout=f, stderr=subprocess.STDOUT, cwd=str(work), env=env)
        try:
            p.wait(timeout=180)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
    text = log.read_text(encoding="utf-8", errors="replace")
    rows = [(int(m.group(2)), int(m.group(1))) for m in re.finditer(r"frame generation: (\d+) presents for (\d+) ticks", text)]
    stalled = "takes %d ms longer" % a.stall_ms in text
    after = [(t, n) for t, n in rows if t >= 300]
    rate = (after[-1][1] - after[0][1]) / (after[-1][0] - after[0][0]) if len(after) >= 2 else 0.0
    ok = stalled and rate >= 3.0
    print(f"{'PASS' if ok else 'FAIL'} framegen_stall: stall injected {stalled}, presents per tick after it {rate:.2f} "
          f"(ticks {after[0][0] if after else '-'}-{after[-1][0] if after else '-'}); exit {p.returncode}; log {log}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
