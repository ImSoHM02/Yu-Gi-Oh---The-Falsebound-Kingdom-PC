#!/usr/bin/env python3
"""Test of flight_view.py on a synthetic recording (no game, no GPU): a square that moves smoothly and pops back once, and three identical
models whose draw order swaps between two ticks. The pairing is recorded the way the first version made it (by draw order, pairs.bin version 1:
the swap must be reported), the way the matching of identical models makes it (by motion, version 2: no swap, reported as matched by motion) and
as an ambiguous match (not paired: not judged). Run: python tools/checks/test_flight_view.py"""
import csv
import os
import struct
import subprocess
import sys
import tempfile
import unittest

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)  # flight_view.py lives in tools/
sys.path.insert(0, TOOLS)
import flight_view as fv  # noqa: E402

W, H = 64, 36
TICKS = list(range(100, 108))
POP_FRAME = 9  # 0-based index of the frame that jumps back


def make_recording(folder, mode="draw_order"):
    os.makedirs(os.path.join(folder, "frames"))
    rows = []
    n = 0
    for t in TICKS:
        for j in range(2):
            x = 6.0 + n * 2.0
            if n == POP_FRAME:
                x = 6.0 + (n - 6) * 2.0
            xx, yy = np.meshgrid(np.arange(W), np.arange(H))
            blob = np.exp(-(((xx - x) ** 2 + (yy - 18) ** 2) / (2 * 5.0 ** 2)))  # a soft blob: smooth motion has a small second difference
            im = np.repeat((blob * 255).astype(np.uint8)[:, :, None], 3, axis=2)
            n += 1
            name = "frames/f%05d.png" % n
            Image.fromarray(im).save(os.path.join(folder, name))
            rows.append([n, name, 500 + n, t, j, "framegen", 0.5 * j, 1, (n - 1) * 16.667, 0.02, 0.4, 16.667 if n > 1 else 0, "%.3f" % ((n - 1) * 16.667 + 0.9), W, H, ""])
    with open(os.path.join(folder, "presents.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["n", "file", "seq", "tick", "index_in_tick", "path", "alpha", "interpolated", "t_ms", "begin_wait_ms", "total_ms", "gap_ms", "done_ms", "width", "height", "note"])
        w.writerows(rows)
    with open(os.path.join(folder, "ticks.csv"), "w") as f:
        f.write("tick,scene,interp,cut,camera,walked,carried,stream_bytes,mats,pairs,moving,jumps,cam_rot_deg,cam_rel_trans,cam_inliers,cam_samples,t_ms,presents\n")
    # three identical models (same ctx), each moving 1 unit per tick along x; at tick 105 the draw order of the first two is swapped
    base = [np.array([0.0, 0.0, 10.0]), np.array([0.5, 0.0, 10.0]), np.array([1.0, 0.0, 10.0])]
    dtype = fv.MAT_DTYPE_V1 if mode == "draw_order" else fv.MAT_DTYPE
    blob = b"FLTP" + struct.pack("<IIII", 1 if mode == "draw_order" else 2, struct.calcsize(fv.TICK_FMT), dtype.itemsize, len(TICKS))
    for k, t in enumerate(TICKS):
        pos_now = [b + np.array([0.1 * k, 0, 0]) for b in base]
        pos_prev = [b + np.array([0.1 * (k - 1), 0, 0]) for b in base]
        if t == 105:
            pos_now = [pos_now[1], pos_now[0], pos_now[2]]  # drawn in a different order this tick
        mats = np.zeros(4, dtype=dtype)
        for i in range(3):
            m = mats[i]
            m["order"] = i
            m["ctx"] = 0xDEAD0001
            m["slot"] = 0
            m["occ"] = i
            m["kind"] = 0
            m["nwords"] = 12
            m["status"] = 3
            m["mode"] = 2
            m["pair"] = i
            v = np.zeros(12, np.float32)
            v[0] = v[5] = v[10] = 1.0
            v[3], v[7], v[11] = pos_now[i]
            a = v.copy()
            a[3], a[7], a[11] = pos_prev[i]
            if t == 105 and mode != "draw_order":
                # drawn in the other order: write 0 is model 1, write 1 is model 0. By motion each is paired with its own model's write of the
                # previous tick; ambiguous: the best partner is recorded but the write is not used
                partner = {0: 1, 1: 0, 2: 2}[i]
                m["pair"] = partner
                a[3], a[7], a[11] = pos_prev[partner]
                m["how"] = 3 if mode == "motion" else 4
                if mode == "ambiguous":
                    m["status"] = 8
            elif mode != "draw_order":
                m["how"] = 2
            if mode != "draw_order":
                m["blk"] = i
                m["inst"], m["pinst"], m["ninst"], m["pninst"] = i, m["pair"], 3, 3
            m["v"], m["a"] = v, a
        m = mats[3]
        m["order"], m["ctx"], m["kind"], m["nwords"], m["status"], m["pair"] = 3, 0xBEEF0002, 2, 7, 1, 0
        if mode != "draw_order":
            m["blk"] = 0xFFFFFFFF
        info = (t, 3, 4, 1 | 8, 1000, 4, 3, 0, 0.0, 0.0, 0, 0, 0)
        blob += struct.pack(fv.TICK_FMT, *info) + mats.tobytes()
    with open(os.path.join(folder, "pairs.bin"), "wb") as f:
        f.write(blob)
    with open(os.path.join(folder, "summary.txt"), "w") as f:
        f.write("Flight recorder\n===============\nframes: 16 (16 with pixels, 0 without)\n")


class FlightViewTest(unittest.TestCase):
    def test_report_pictures_and_swap(self):
        with tempfile.TemporaryDirectory() as d:
            make_recording(d)
            r = subprocess.run([sys.executable, os.path.join(TOOLS, "flight_view.py"), d, "--top", "3"], capture_output=True, text=True, timeout=300)
            self.assertEqual(r.returncode, 0, r.stderr)
            out = r.stdout
            self.assertIn("presents: 16 (16 with pixels)", out)
            self.assertIn("FLAGGED", out)  # the popping frame
            self.assertIn("PAIRING SWAP", out)  # the three identical models
            self.assertIn("tick 105", out)
            self.assertIn("ticks where identical models were paired with the wrong partner (a swap in draw order): 1 -- ticks 105", out)
            for f in ("report.txt", "flicker.csv", "contact_sheet.png", "worst_frames.png", "preview.apng"):
                self.assertTrue(os.path.getsize(os.path.join(d, "view", f)) > 0, f)
            with open(os.path.join(d, "view", "flicker.csv")) as f:
                rows = list(csv.DictReader(f))
            worst = max(rows, key=lambda r: float(r["e"]))
            self.assertIn(int(worst["n"]), (POP_FRAME, POP_FRAME + 1, POP_FRAME + 2))  # the pop is frame 10 (1-based), the neighbours see it too
            r2 = subprocess.run([sys.executable, os.path.join(TOOLS, "flight_view.py"), d, "--tick", "105"], capture_output=True, text=True, timeout=60)
            self.assertEqual(r2.returncode, 0, r2.stderr)
            self.assertIn("PAIRING SWAP", r2.stdout)

    def test_motion_pairing_is_not_a_swap(self):
        with tempfile.TemporaryDirectory() as d:
            make_recording(d, "motion")
            r = subprocess.run([sys.executable, os.path.join(TOOLS, "flight_view.py"), d, "--no-pictures"], capture_output=True, text=True, timeout=300)
            self.assertEqual(r.returncode, 0, r.stderr)
            out = r.stdout
            self.assertNotIn("PAIRING SWAP", out)
            self.assertIn("(a swap in draw order): 0", out)
            self.assertIn("matched by motion because the draw order had changed in ticks 105", out)
            self.assertIn("recording version 2", out)

    def test_ambiguous_match_is_not_judged_but_reported(self):
        with tempfile.TemporaryDirectory() as d:
            make_recording(d, "ambiguous")
            r = subprocess.run([sys.executable, os.path.join(TOOLS, "flight_view.py"), d, "--no-pictures"], capture_output=True, text=True, timeout=300)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertNotIn("PAIRING SWAP", r.stdout)
            self.assertIn("ambiguous (drawn as the tick has them, not interpolated) in ticks 105", r.stdout)
            r2 = subprocess.run([sys.executable, os.path.join(TOOLS, "flight_view.py"), d, "--tick", "105"], capture_output=True, text=True, timeout=60)
            self.assertEqual(r2.returncode, 0, r2.stderr)
            self.assertIn("AMBIGUOUS", r2.stdout)

    def test_roi_excludes_the_pop(self):
        with tempfile.TemporaryDirectory() as d:
            make_recording(d)
            r = subprocess.run([sys.executable, os.path.join(TOOLS, "flight_view.py"), d, "--roi", "0,0,64,5", "--no-pictures", "--min-e", "5"], capture_output=True, text=True, timeout=300)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertNotIn("FLAGGED", r.stdout)  # the square is not in the top rows


if __name__ == "__main__":
    unittest.main()
