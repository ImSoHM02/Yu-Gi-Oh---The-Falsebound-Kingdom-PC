#!/usr/bin/env python3
"""flight_view.py FOLDER [options]: looks at a folder the flight recorder saved (port/docs/flight-recorder.md).

    python port/tools/flight_view.py flight/20261011_153012
    python port/tools/flight_view.py flight/20261011_153012 --roi 0.3,0.2,0.8,0.9      # measure flicker in that part of the picture only
    python port/tools/flight_view.py flight/20261011_153012 --tick 4312                # dump the matrix pairing of one tick

It writes, into FOLDER/view/ (or --out):
    contact_sheet.png   frames spread over the recording, each labelled with its number, tick, position in the tick and alpha
    worst_frames.png    the frames that break the motion the most: previous | frame | next | difference from their average
    preview.apng        the recording as an animation, in real time scaled by --speed (default 0.5); also preview.mp4 when ffmpeg is found
    flicker.csv         the flicker measure of every frame
    report.txt          what the recording holds, the flicker measure, the worst frames with how their matrices were paired, and the pairing
                        problems found (identical models whose order or pairing swapped between ticks, refused jumps, cuts)
and prints the report.

Needs numpy and Pillow (pip install numpy pillow). No other tool; ffmpeg is used for the .mp4 only if it is found.

The flicker measure (the one of the 2026-10-10 flicker investigation): for a frame f_n with neighbours f_(n-1) and f_(n+1)
    e_n = mean |f_n - (f_(n-1) + f_(n+1)) / 2|          s_n = mean |f_(n+1) - f_(n-1)| / 2
over the region. In smooth motion a frame lies between its neighbours, so e is small against s; a frame that does not (a model that
jumps to another place and back, one that disappears for a frame) has a large e. Frames equal to the one before are skipped
(a still scene's repeated frames would otherwise hide the pops). A frame is flagged when e is both large (>= --min-e and several times the
median) and a good part of s (ratio e/s >= 0.7).
"""
import argparse
import csv
import itertools
import os
import shutil
import struct
import subprocess
import sys
from collections import Counter, defaultdict

try:
    import numpy as np
    from PIL import Image, ImageDraw, ImageFont
except ImportError:  # pragma: no cover
    sys.exit("flight_view.py needs numpy and Pillow: pip install numpy pillow")

STATUS = ["unpaired", "still", "lerp", "slerp", "camera-only", "REFUSED (jump)", "CUT", "tick not interpolated", "AMBIGUOUS (identical models)"]
ST_AMBIGUOUS = 8
USED_STATUS = (1, 2, 3, 4)  # paired and shown through the pairing: still, lerp, slerp, camera-only (refused, cut, ambiguous and unpaired writes are drawn as the tick has them)
HOW = ["unique", "same", "draw order", "MOTION", "AMBIGUOUS", "new", "draw order (large group)"]
HOW_NONE, HOW_SAME, HOW_ORDER, HOW_MOTION, HOW_AMBIGUOUS, HOW_NEW, HOW_WINDOW = range(7)
KIND = ["pos", "nrm", "proj"]
_V1_FIELDS = [("order", "<u4"), ("ctx", "<u4"), ("slot", "<u2"), ("occ", "<u2"), ("kind", "u1"), ("nwords", "u1"), ("status", "u1"),
              ("mode", "u1"), ("pair", "<i4"), ("motion", "<f4"), ("turn", "<f4"), ("v", "<f4", (12,)), ("a", "<f4", (12,))]
MAT_DTYPE_V1 = np.dtype(_V1_FIELDS)
# version 2 adds how models drawn from the same data were told apart (port_flight.h PortFlightMat)
MAT_DTYPE = np.dtype(_V1_FIELDS + [("blk", "<u4"), ("inst", "<u2"), ("pinst", "<u2"), ("ninst", "<u2"), ("pninst", "<u2"), ("how", "u1"), ("pad", "u1"),
                                   ("cost", "<f4"), ("cost_alt", "<f4")])
TICK_FMT = "<IiIIIiiiffiiQ"  # tick scene nmats flags stream_bytes pairs moving jumps cam_rot cam_trans inliers samples t_ns
TICK_KEYS = ["tick", "scene", "nmats", "flags", "stream_bytes", "pairs", "moving", "jumps", "cam_rot_deg", "cam_rel_trans", "cam_inliers",
             "cam_samples", "t_ns"]


# ---- loading -------------------------------------------------------------------------------------------------------------------

def load_presents(folder):
    rows = []
    with open(os.path.join(folder, "presents.csv"), newline="", encoding="utf-8") as f:
        for r in csv.DictReader(f):
            rows.append({
                "n": int(r["n"]), "file": r["file"], "seq": int(r["seq"]), "tick": int(r["tick"]), "j": int(r["index_in_tick"]),
                "path": r["path"], "alpha": float(r["alpha"]), "interp": int(r["interpolated"]), "t_ms": float(r["t_ms"]),
                "begin_wait_ms": float(r["begin_wait_ms"]), "total_ms": float(r["total_ms"]), "gap_ms": float(r["gap_ms"]),
                "done_ms": float(r["done_ms"]) if r["done_ms"] else None, "w": int(r["width"]), "h": int(r["height"]), "note": r["note"],
            })
    return rows


def load_pairs(folder):
    """{tick: (info dict, mats structured array)} in file order; {} if the file is missing."""
    path = os.path.join(folder, "pairs.bin")
    if not os.path.exists(path):
        return {}
    data = open(path, "rb").read()
    if data[:4] != b"FLTP":
        sys.exit("pairs.bin: not a flight recorder file")
    version, tick_size, mat_size, nticks = struct.unpack_from("<IIII", data, 4)
    file_dtype = {1: MAT_DTYPE_V1, 2: MAT_DTYPE}.get(version)
    if file_dtype is None or mat_size != file_dtype.itemsize or tick_size != struct.calcsize(TICK_FMT):
        sys.exit("pairs.bin: version %d, tick record %d bytes, matrix record %d bytes: this flight_view.py does not read it" % (version, tick_size, mat_size))
    off = 20
    out = {}
    for _ in range(nticks):
        info = dict(zip(TICK_KEYS, struct.unpack_from(TICK_FMT, data, off)))
        off += tick_size
        n = info["nmats"]
        raw = np.frombuffer(data, dtype=file_dtype, count=n, offset=off)
        off += n * mat_size
        if version == 1:  # a recording made before identical models were matched by motion: every pairing is by draw order
            mats = np.zeros(n, dtype=MAT_DTYPE)
            for name in file_dtype.names:
                mats[name] = raw[name]
            mats["blk"] = 0xFFFFFFFF
            mats["inst"] = mats["pinst"] = mats["ninst"] = mats["pninst"] = 0xFFFF
        else:
            mats = raw
        info["version"] = version
        out[info["tick"]] = (info, mats)
    return out


def load_frames(folder, presents, roi):
    """The frames inside `roi` (x0, y0, x1, y1 pixels), as uint8 arrays; None for a frame without pixels."""
    frames = []
    for p in presents:
        if not p["file"] or not os.path.exists(os.path.join(folder, p["file"])):
            p["file"] = ""
            frames.append(None)
            continue
        im = Image.open(os.path.join(folder, p["file"])).convert("RGB")
        a = np.asarray(im)
        if roi is not None:
            x0, y0, x1, y1 = roi
            a = a[y0:y1, x0:x1]
        frames.append(a)
    return frames


def parse_roi(text, w, h):
    if not text:
        return None
    v = [float(x) for x in text.split(",")]
    if len(v) != 4:
        sys.exit("--roi expects x0,y0,x1,y1 (pixels of a recorded frame, or fractions 0..1)")
    if all(0.0 <= x <= 1.0 for x in v):
        v = [v[0] * w, v[1] * h, v[2] * w, v[3] * h]
    x0, y0, x1, y1 = [int(round(x)) for x in v]
    x0, y0 = max(0, x0), max(0, y0)
    x1, y1 = min(w, x1), min(h, y1)
    if x1 - x0 < 2 or y1 - y0 < 2:
        sys.exit("--roi is empty")
    return (x0, y0, x1, y1)


# ---- the flicker measure ---------------------------------------------------------------------------------------------------------

def flicker(frames):
    """Per distinct frame: (index, e, s, ratio, index of the distinct frame before, index of the one after). Frames without pixels and exact
    repeats of the frame before are left out."""
    idx = []
    imgs = []
    prev = None
    for i, f in enumerate(frames):
        if f is None:
            continue
        if prev is not None and prev.shape == f.shape and np.array_equal(prev, f):
            continue
        imgs.append(f.astype(np.int16))
        idx.append(i)
        prev = f
    rows = []
    for k in range(1, len(imgs) - 1):
        a, b, c = imgs[k - 1], imgs[k], imgs[k + 1]
        if not (a.shape == b.shape == c.shape):
            continue
        e = float(np.abs(b - (a + c) / 2.0).mean())
        s = float(np.abs(c - a).mean() / 2.0)
        rows.append((idx[k], e, s, e / max(s, 1e-3), idx[k - 1], idx[k + 1]))
    return rows


def flagged(rows, min_e, ratio_min):
    if not rows:
        return set(), 0.0
    med = float(np.median([r[1] for r in rows]))
    thr = max(min_e, 4.0 * med)
    return {r[0] for r in rows if r[1] >= thr and r[3] >= ratio_min}, thr


# ---- the pairing analysis ----------------------------------------------------------------------------------------------------------

def trans(m):
    return np.array([m["v"][3], m["v"][7], m["v"][11]], dtype=np.float64)


def trans_prev(m):
    return np.array([m["a"][3], m["a"][7], m["a"][11]], dtype=np.float64)


def best_assignment(d):
    """Minimum-cost assignment of the n rows of d (n x k, n <= k) to distinct columns. Returns (cost, columns)."""
    n, k = d.shape
    if k <= 7:
        best, best_p = None, None
        for p in itertools.permutations(range(k), n):
            c = float(sum(d[i][p[i]] for i in range(n)))
            if best is None or c < best - 1e-12:
                best, best_p = c, p
        return best, best_p
    try:
        from scipy.optimize import linear_sum_assignment
        r, c = linear_sum_assignment(d)
        return float(d[r, c].sum()), tuple(int(x) for x in c)
    except Exception:  # noqa: BLE001
        used, cols, total = set(), [], 0.0
        for i in range(n):  # greedy: good enough to notice a swap
            j = min((j for j in range(k) if j not in used), key=lambda j: d[i][j])
            used.add(j), cols.append(j)
            total += float(d[i][j])
        return total, tuple(cols)


def swap_analysis(mats, prev_mats=None):
    """Judges the pairing that was USED. Groups of position matrices with the same identity (the same draw: identical models) in one tick: the
    total motion the recorded pairing implies (each write against the previous-tick values it was paired with) against the best matching of the
    group to the previous tick writes with that identity (all of them, when the previous tick is given; otherwise the partners it used).
    Only writes that were shown through the pairing are judged (status still, lerp, slerp, camera-only); refused, cut, ambiguous and unpaired writes are drawn as
    the tick has them. Returns a list of dicts."""
    groups = defaultdict(list)
    for m in mats:
        if m["kind"] == 0 and m["pair"] >= 0 and int(m["status"]) in USED_STATUS:
            groups[(int(m["ctx"]), int(m["slot"]))].append(m)
    prevgroups = defaultdict(list)
    if prev_mats is not None:
        for m in prev_mats:
            if m["kind"] == 0:
                prevgroups[(int(m["ctx"]), int(m["slot"]))].append(m)
    out = []
    for key, g in groups.items():
        if len(g) < 2:
            continue
        ctx, slot = key
        cur = np.array([trans(m) for m in g])
        used = np.array([trans_prev(m) for m in g])  # the values of the partner each write was paired with
        cands = [trans(m) for m in prevgroups.get(key, [])]
        cand = np.array(cands) if len(cands) >= len(g) else used
        n = len(g)
        d = np.linalg.norm(cur[:, None, :] - cand[None, :, :], axis=2)
        cost_used = float(np.linalg.norm(cur - used, axis=1).sum())
        best, best_p = best_assignment(d)
        spread = float(np.mean(np.linalg.norm(cur - cur.mean(axis=0), axis=1)))
        out.append({"ctx": ctx, "slot": slot, "n": n, "cost_occ": cost_used, "cost_best": best, "perm": best_p, "spread": spread,
                    "swap": best < 0.7 * cost_used and cost_used - best > 1e-3, "orders": [int(m["order"]) for m in g]})
    out.sort(key=lambda x: -(x["cost_occ"] - x["cost_best"]))
    return out


def order_signature(mats):
    return [int(m["ctx"]) for m in mats if m["kind"] == 0]


def how_counts(mats):
    """How the blocks of matrix writes (one per draw) were matched with the previous tick: {how: number of blocks}."""
    seen = {}
    for m in mats:
        if m["kind"] != 2:
            seen.setdefault(int(m["blk"]), int(m["how"]))
    return Counter(seen.values())


def describe_tick(info, mats, prev_block):
    lines = []
    flags = info["flags"]
    lines.append("tick %d (scene %d): %d matrix writes, %d paired, %d moving, %d refused as jumps%s%s%s; stream %d bytes" % (
        info["tick"], info["scene"], info["nmats"], info["pairs"], info["moving"], info["jumps"],
        ", CUT" if flags & 2 else "", ", camera moved (%.2f deg, %.3f of the distance)" % (info["cam_rot_deg"], info["cam_rel_trans"]) if flags & 4 else "",
        "" if flags & 1 else ", NOT interpolated", info["stream_bytes"]))
    for k in (0, 1, 2):
        c = Counter(int(m["status"]) for m in mats if m["kind"] == k)
        if c:
            lines.append("   %s matrices: %s" % (KIND[k], ", ".join("%d %s" % (v, STATUS[s]) for s, v in sorted(c.items()))))
    groups = Counter()
    for m in mats:
        if m["kind"] == 0:
            groups[int(m["ctx"])] += 1
    multi = sorted(((n, c) for c, n in groups.items() if n > 1), reverse=True)
    v2 = info.get("version", 1) >= 2
    if multi:
        lines.append("   draws that are drawn more than once with the same identity (identical models, told apart by %s): %s" %
                     ("motion, then draw order" if v2 else "draw order only", ", ".join("%dx %08x" % (n, c) for n, c in multi[:6])))
    if v2:
        hc = how_counts(mats)
        if any(h != HOW_NONE for h in hc):
            lines.append("   blocks of identical models matched with the previous tick: " + ", ".join("%d %s" % (v, HOW[h]) for h, v in sorted(hc.items()) if h != HOW_NONE))
    prev_mats = prev_block[1] if prev_block is not None else None
    for s in swap_analysis(mats, prev_mats)[:4]:
        if s["swap"]:
            lines.append("   >> PAIRING SWAP: %dx %08x (slot %d): the pairing that was used moves the objects %.3f in total, but %.3f if they were matched %s -- "
                         "the draw order of identical models changed between ticks, so this tick's in-between frames blend one model's matrix with another's"
                         % (s["n"], s["ctx"], s["slot"], s["cost_occ"], s["cost_best"], "->".join("%d" % x for x in s["perm"])))
        else:
            lines.append("   pairing of %dx %08x (slot %d): the pairing used moves the objects %.3f in total (best possible %.3f): fine" % (s["n"], s["ctx"], s["slot"], s["cost_occ"], s["cost_best"]))
    if prev_block is not None:
        a = order_signature(prev_block[1])
        b = order_signature(mats)
        if a != b:
            same = sum(1 for x, y in zip(a, b) if x == y)
            lines.append("   draw order of the model blocks changed from the previous tick: %d position matrices before, %d now, %d of the first %d in the same place" %
                         (len(a), len(b), same, min(len(a), len(b))))
    return lines


def dump_tick(pairs, tick, out_csv=None):
    if tick not in pairs:
        sys.exit("tick %d is not in pairs.bin (it has %d..%d)" % (tick, min(pairs), max(pairs)))
    info, mats = pairs[tick]
    ks = sorted(pairs)
    pb = pairs.get(ks[ks.index(tick) - 1]) if ks.index(tick) > 0 else None
    for ln in describe_tick(info, mats, pb):
        print(ln)
    rows = []
    for m in mats:
        t = trans(m)
        tp = trans_prev(m)
        rows.append([int(m["order"]), KIND[m["kind"]], int(m["slot"]), "%08x" % m["ctx"], int(m["occ"]), STATUS[m["status"]], HOW[m["how"]] if info.get("version", 1) >= 2 and m["how"] < len(HOW) else "", int(m["pair"]),
                     "%.5f" % m["motion"], "%.2f" % m["turn"], "%.4f" % np.linalg.norm(t - tp) if m["pair"] >= 0 and m["kind"] == 0 else "",
                     "%.3f,%.3f,%.3f" % tuple(t) if m["kind"] == 0 else ""])
    hdr = ["order", "kind", "slot", "ctx", "occ", "status", "matched_by", "pair_in_previous_tick", "motion", "turn_deg", "moved_view_space", "translation"]
    if out_csv:
        with open(out_csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(hdr)
            w.writerows(rows)
        print("wrote", out_csv)
    else:
        print("\t".join(hdr))
        for r in rows[:200]:
            print("\t".join(str(x) for x in r))
        if len(rows) > 200:
            print("... %d more (use --csv)" % (len(rows) - 200))


# ---- pictures ------------------------------------------------------------------------------------------------------------------------

def font(size=14):
    for name in ("segoeui.ttf", "arial.ttf", "DejaVuSans.ttf"):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    return ImageFont.load_default()


def label(im, text, color=(255, 255, 255), bg=(0, 0, 0, 170)):
    d = ImageDraw.Draw(im, "RGBA")
    f = font(max(11, im.width // 40))
    box = d.textbbox((0, 0), text, font=f)
    d.rectangle((0, 0, box[2] + 6, box[3] + 6), fill=bg)
    d.text((3, 2), text, fill=color, font=f)


def thumb(folder, p, width):
    im = Image.open(os.path.join(folder, p["file"])).convert("RGB")
    h = max(1, round(im.height * width / im.width))
    return im.resize((width, h), Image.LANCZOS)


def contact_sheet(folder, presents, flagged_idx, path, cols=6, maxn=36, tw=320):
    have = [i for i, p in enumerate(presents) if p["file"]]
    if not have:
        return
    step = max(1, len(have) // maxn)
    pick = have[::step][:maxn]
    pick = sorted(set(pick) | set(i for i in (flagged_idx or [])[:12] if i in set(have)))
    first = thumb(folder, presents[pick[0]], tw)
    th = first.height
    rows = (len(pick) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * tw, rows * th), (20, 20, 20))
    for k, i in enumerate(pick):
        p = presents[i]
        im = thumb(folder, p, tw)
        label(im, "#%d  tick %d.%s  a=%.2f" % (p["n"], p["tick"], "live" if p["j"] < 0 else p["j"], p["alpha"]),
              (255, 120, 120) if i in (flagged_idx or ()) else (255, 255, 255))
        if i in (flagged_idx or ()):
            ImageDraw.Draw(im).rectangle((0, 0, im.width - 1, im.height - 1), outline=(255, 40, 40), width=3)
        sheet.paste(im, ((k % cols) * tw, (k // cols) * th))
    sheet.save(path)


def worst_sheet(folder, presents, nb, order, path, tw=300):
    """order: indices (into presents) of the frames to show, worst first; nb: {index: (index before, index after)} of the distinct frames."""
    show = [i for i in order if i in nb][:6]
    if not show:
        return
    sheet = None
    for r, i in enumerate(show):
        trio = (nb[i][0], i, nb[i][1])
        ims = [thumb(folder, presents[j], tw) for j in trio]
        a = np.asarray(ims[0]).astype(np.int16)
        b = np.asarray(ims[1]).astype(np.int16)
        c = np.asarray(ims[2]).astype(np.int16)
        diff = np.clip(np.abs(b - (a + c) / 2.0) * 4, 0, 255).astype(np.uint8)
        dim = Image.fromarray(diff)
        for im, j in zip(ims, trio):
            p = presents[j]
            label(im, "#%d tick %d.%s a=%.2f" % (p["n"], p["tick"], "live" if p["j"] < 0 else p["j"], p["alpha"]), (255, 120, 120) if j == i else (255, 255, 255))
        label(dim, "|frame - mean of neighbours| x4")
        if sheet is None:
            sheet = Image.new("RGB", (4 * tw, len(show) * ims[0].height), (20, 20, 20))
        for k, im in enumerate(ims + [dim]):
            sheet.paste(im, (k * tw, r * ims[0].height))
    sheet.save(path)


def write_preview(folder, presents, outdir, speed, width=640, ffmpeg=None):
    have = [i for i, p in enumerate(presents) if p["file"]]
    if len(have) < 2:
        return []
    ims, durs = [], []
    for k, i in enumerate(have):
        p = presents[i]
        im = thumb(folder, p, width)
        label(im, "#%d tick %d.%s a=%.2f" % (p["n"], p["tick"], "live" if p["j"] < 0 else p["j"], p["alpha"]))
        ims.append(im)
        nxt = presents[have[k + 1]]["t_ms"] if k + 1 < len(have) else p["t_ms"] + 16.7
        durs.append(max(1, int(round((nxt - p["t_ms"]) / max(speed, 0.01)))))
    made = []
    path = os.path.join(outdir, "preview.apng")
    ims[0].save(path, format="PNG", save_all=True, append_images=ims[1:], duration=durs, loop=0)
    made.append(path)
    ff = ffmpeg or shutil.which("ffmpeg")
    if ff:
        mp4 = os.path.join(outdir, "preview.mp4")
        fps = max(1.0, 1000.0 / max(1.0, float(np.median(durs))))
        try:
            subprocess.run([ff, "-y", "-loglevel", "error", "-framerate", "%.3f" % fps, "-i", os.path.join(folder, "frames", "f%05d.png"),
                            "-vf", "scale=trunc(iw/2)*2:trunc(ih/2)*2", "-pix_fmt", "yuv420p", mp4], check=True, timeout=300)
            made.append(mp4)
        except Exception as e:  # noqa: BLE001
            print("ffmpeg preview skipped:", e)
    return made


# ---- main ----------------------------------------------------------------------------------------------------------------------------

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder", help="a folder saved by the flight recorder (flight/<date-time>)")
    ap.add_argument("--roi", default="", help="x0,y0,x1,y1 of the region to measure, in pixels of a recorded frame, or fractions 0..1 (default: the whole frame)")
    ap.add_argument("--out", default="", help="where the pictures and the report go (default: FOLDER/view)")
    ap.add_argument("--top", type=int, default=10, help="how many of the worst frames to list (default 10)")
    ap.add_argument("--min-e", type=float, default=0.5, help="a frame needs at least this mean difference from its neighbours' average to be flagged (default 0.5 of 255)")
    ap.add_argument("--ratio", type=float, default=0.7, help="... and e/s of at least this (default 0.7)")
    ap.add_argument("--speed", type=float, default=0.5, help="playback speed of preview.apng against real time (default 0.5)")
    ap.add_argument("--cols", type=int, default=6)
    ap.add_argument("--tick", type=int, default=None, help="only dump the matrix pairing of this game tick (add --csv FILE to export it)")
    ap.add_argument("--csv", default="", help="with --tick: write the pairing table to this file")
    ap.add_argument("--no-pictures", action="store_true", help="the report and flicker.csv only")
    ap.add_argument("--ffmpeg", default="", help="path of ffmpeg for preview.mp4 (default: the one on PATH, if any)")
    a = ap.parse_args()

    folder = a.folder
    if not os.path.isfile(os.path.join(folder, "presents.csv")):
        sys.exit("%s has no presents.csv: pass a folder the flight recorder saved" % folder)
    pairs = load_pairs(folder)
    if a.tick is not None:
        dump_tick(pairs, a.tick, a.csv or None)
        return
    presents = load_presents(folder)
    if not presents:
        sys.exit("presents.csv is empty")
    outdir = a.out or os.path.join(folder, "view")
    os.makedirs(outdir, exist_ok=True)
    w, h = presents[0]["w"], presents[0]["h"]
    roi = parse_roi(a.roi, w, h)
    frames = load_frames(folder, presents, roi)
    rows = flicker(frames)
    flag, thr = flagged(rows, a.min_e, a.ratio)

    rep = []
    rep.append("Flight recorder folder: %s" % os.path.abspath(folder))
    summ = os.path.join(folder, "summary.txt")
    if os.path.exists(summ):
        rep.append("")
        rep.extend(l.rstrip() for l in open(summ, encoding="utf-8").read().splitlines()[:9] if l.strip() and not l.startswith("=="))
    npx = sum(1 for p in presents if p["file"])
    ts = [p["t_ms"] for p in presents]
    gaps = [presents[i]["t_ms"] - presents[i - 1]["t_ms"] for i in range(1, len(presents))]
    rep.append("")
    rep.append("presents: %d (%d with pixels), %.3f s, %.1f per second; gaps between presents: median %.2f ms, longest %.2f ms" %
               (len(presents), npx, (ts[-1] - ts[0]) / 1000.0, (len(presents) - 1) / max((ts[-1] - ts[0]) / 1000.0, 1e-9) if len(presents) > 1 else 0,
                float(np.median(gaps)) if gaps else 0.0, max(gaps) if gaps else 0.0))
    seqs = [p["seq"] for p in presents]
    missing = sum(seqs[i] - seqs[i - 1] - 1 for i in range(1, len(seqs)))
    if missing:
        rep.append("!! %d presents between the first and last frame were not recorded (the capture was skipped: see summary.txt for why)" % missing)
    longgaps = [(presents[i]["n"], g) for i, g in enumerate(gaps, 1) if g > 1.5 * float(np.median(gaps))] if gaps else []
    if longgaps:
        rep.append("presents that came later than 1.5x the usual spacing (frames the display may have shown twice): %d, e.g. %s" %
                   (len(longgaps), ", ".join("#%d (%.1f ms)" % x for x in longgaps[:6])))
    ptick = Counter(p["tick"] for p in presents)
    rep.append("ticks: %d, presents per tick: %s" % (len(ptick), ", ".join("%d x%d" % (k, v) for k, v in sorted(Counter(ptick.values()).items()))))
    if not pairs:
        rep.append("(no pairing data: frame generation was off, or the recorder saw no tick; the live 30 Hz path has none)")

    rep.append("")
    region = "the whole frame" if roi is None else "region %d,%d-%d,%d" % roi
    rep.append("flicker measure over %s: %d distinct frames measured" % (region, len(rows)))
    worst = []
    if rows:
        med_e = float(np.median([r[1] for r in rows]))
        rr = np.array([r[3] for r in rows])
        rep.append("   e (difference from the neighbours' average): median %.3f, max %.3f; s (motion): median %.3f; e/s: median %.2f, p90 %.2f, max %.2f" %
                   (med_e, max(r[1] for r in rows), float(np.median([r[2] for r in rows])), float(np.median(rr)), float(np.percentile(rr, 90)), float(rr.max())))
        rep.append("   flagged (e >= %.2f and e/s >= %.2f): %d frame(s)%s" % (thr, a.ratio, len(flag), "" if flag else " -- no frame breaks the motion in this region"))
        worst = sorted(rows, key=lambda r: -r[1])[: a.top]
    with open(os.path.join(outdir, "flicker.csv"), "w", newline="") as f:
        wr = csv.writer(f)
        wr.writerow(["n", "tick", "index_in_tick", "alpha", "e", "s", "ratio", "flagged"])
        for i, e, s, r, _pi, _ni in rows:
            p = presents[i]
            wr.writerow([p["n"], p["tick"], p["j"], "%.4f" % p["alpha"], "%.4f" % e, "%.4f" % s, "%.4f" % r, int(i in flag)])

    tick_order = sorted(pairs)
    if worst:
        rep.append("")
        rep.append("the %d frames that depart most from their neighbours (worst first):" % len(worst))
        for i, e, s, r, pi, ni in worst:
            p = presents[i]
            rep.append("")
            rep.append("* frame #%d  tick %d, present %s of the tick, alpha %.3f  e=%.3f s=%.3f e/s=%.2f %s (compared with #%d and #%d)" %
                       (p["n"], p["tick"], "live" if p["j"] < 0 else p["j"], p["alpha"], e, s, r, "FLAGGED" if i in flag else "", presents[pi]["n"], presents[ni]["n"]))
            rep.append("   timing: spacing before it %.2f ms, aurora_begin_frame waited %.2f ms, the present took %.2f ms; file %s" %
                       (p["gap_ms"], p["begin_wait_ms"], p["total_ms"], p["file"]))
            if p["tick"] in pairs:
                k = tick_order.index(p["tick"])
                for ln in describe_tick(pairs[p["tick"]][0], pairs[p["tick"]][1], pairs[tick_order[k - 1]] if k > 0 and tick_order[k - 1] == p["tick"] - 1 else None):
                    rep.append("   " + ln)
            else:
                rep.append("   (no pairing data for tick %d)" % p["tick"])

    # pairing problems over the whole recording, whether or not a frame was flagged
    swaps, order_changes, refused, cuts = [], [], 0, 0
    by_how = Counter()
    motion_ticks, ambiguous_ticks = [], []
    for k, t in enumerate(tick_order):
        info, mats = pairs[t]
        prev_mats = pairs[tick_order[k - 1]][1] if k > 0 and tick_order[k - 1] == t - 1 else None
        for s in swap_analysis(mats, prev_mats):
            if s["swap"]:
                swaps.append((t, s))
        if info["version"] >= 2:
            hc = how_counts(mats)
            by_how.update(hc)
            if hc.get(HOW_MOTION, 0):
                motion_ticks.append(t)
            if hc.get(HOW_AMBIGUOUS, 0):
                ambiguous_ticks.append(t)
        if k > 0 and tick_order[k - 1] == t - 1 and order_signature(pairs[tick_order[k - 1]][1]) != order_signature(mats):
            order_changes.append(t)
        refused += int(np.count_nonzero(mats["status"] == 5))
        cuts += 1 if info["flags"] & 2 else 0
    if pairs:
        rep.append("")
        rep.append("pairing over the whole recording (%d ticks):" % len(tick_order))
        rep.append("   ticks where identical models were paired with the wrong partner (a swap in draw order): %d%s" %
                   (len(set(t for t, _ in swaps)), (" -- ticks " + ", ".join(str(t) for t in sorted(set(t for t, _ in swaps))[:20])) if swaps else ""))
        if any(info["version"] >= 2 for info, _ in pairs.values()):
            rep.append("   how the blocks of identical models were matched (recording version 2): " +
                       (", ".join("%d %s" % (v, HOW[h]) for h, v in sorted(by_how.items()) if h != HOW_NONE) or "no identical models were matched (none drawn more than once, or the matching was switched off)") +
                       ("; matched by motion because the draw order had changed in ticks " + ", ".join(str(t) for t in motion_ticks[:20]) if motion_ticks else "") +
                       ("; ambiguous (drawn as the tick has them, not interpolated) in ticks " + ", ".join(str(t) for t in ambiguous_ticks[:20]) if ambiguous_ticks else ""))
        else:
            rep.append("   (recording version 1: made before identical models were matched by motion, every pairing is by draw order)")
        rep.append("   ticks whose draw order of the model blocks differs from the previous tick's: %d%s" %
                   (len(order_changes), (" -- ticks " + ", ".join(str(t) for t in order_changes[:20])) if order_changes else ""))
        rep.append("   matrix writes refused as jumps (stepped at 30 Hz): %d; ticks that were scene cuts: %d" % (refused, cuts))
        allstat = Counter()
        for _, mats in pairs.values():
            allstat.update(int(s) for s in mats["status"][mats["kind"] == 0])
        rep.append("   position matrices by status: " + ", ".join("%d %s" % (v, STATUS[s]) for s, v in sorted(allstat.items())))

    text = "\n".join(rep) + "\n"
    with open(os.path.join(outdir, "report.txt"), "w", encoding="utf-8") as f:
        f.write(text)
    print(text)

    if not a.no_pictures:
        flag_idx = sorted(flag)
        contact_sheet(folder, presents, flag_idx, os.path.join(outdir, "contact_sheet.png"), cols=a.cols)
        worst_sheet(folder, presents, {r[0]: (r[4], r[5]) for r in rows}, [r[0] for r in worst], os.path.join(outdir, "worst_frames.png"))
        made = write_preview(folder, presents, outdir, a.speed, ffmpeg=a.ffmpeg or None)
        print("wrote into %s: contact_sheet.png, worst_frames.png, flicker.csv, report.txt%s" % (outdir, "".join(", " + os.path.basename(m) for m in made)))


if __name__ == "__main__":
    main()
