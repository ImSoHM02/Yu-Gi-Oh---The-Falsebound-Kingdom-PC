#!/usr/bin/env python3
"""Checks of the settings menu that need a running game (docs: docs/settings-menu.md, "Verification").

  menu_checks.py shots  --exe E --disc D --card-dir C --out DIR [--contexts title,map,battle] [--aspects 43,169]
        screenshots of every menu tab over the title, the first map's HUD and a battle demo at 4:3 and 16:9, and one contact sheet per tab
  menu_checks.py hud    --exe E --disc D --card-dir C --out DIR
        the title's STORY / CHALLENGE screen with the menu never opened, opened and closed again, and open: pixel differences
  menu_checks.py audio  --exe E --baseline-exe B --disc D --card-dir C --out DIR
        WAV dumps at the default volumes against a build without the menu (identical?) and with audio.music / audio.sfx / audio.master /
        audio.mute changed

Every run uses the scratch card folder given, a scratch settings file in --out, --mute, PORT_TURBO=1 and the window position
PORT_WINDOW_POS (default 2080,100: the second monitor of the development machine; set it for another layout). Needs Pillow and
numpy. Screenshots are game content: keep --out outside the repository.
"""
import argparse
import hashlib
import os
import subprocess
import sys
import wave
from pathlib import Path

HERE = Path(__file__).resolve().parent
TABS = ["graphics", "audio", "controls", "enhancements", "mods", "developer", "help"]
FIRST_FRAME = {"title": 400, "map": 8400, "battle": 1900}


def base_cmd(a, ini):
    # --developer: the shots include the Developer tab, which is hidden without it (release blocker R13)
    return [a.exe, "--disc", a.disc, "--card-dir", a.card_dir, "--settings", str(ini), "--mute", "--log-every", "0", "--developer"]


def env_for(extra=None):
    e = dict(os.environ, PORT_WINDOW_POS=os.environ.get("PORT_WINDOW_POS", "2080,100"), PORT_TURBO="1")
    e.update(extra or {})
    return e


def fresh(path):
    path = Path(path)
    if path.exists():
        path.unlink()
    return path


# ---- shots --------------------------------------------------------------------------------------------------------------

def context(name):
    if name == "title":
        return [], {}, None
    if name == "map":
        script = subprocess.check_output([sys.executable, str(HERE.parent / "story_input.py")], text=True).strip()
        return [], {}, script
    if name == "battle":
        return [], {"PORT_SEED": "1"}, None
    raise SystemExit("unknown context " + name)


def cmd_shots(a):
    from PIL import Image, ImageDraw

    out = Path(a.out)
    contexts = a.contexts.split(",")
    aspects = a.aspects.split(",")
    for ctx in contexts:
        extra, env, script = context(ctx)
        first = FIRST_FRAME[ctx]
        for asp in aspects:
            wide = asp == "169"
            d = out / f"{ctx}_{asp}"
            d.mkdir(parents=True, exist_ok=True)
            for f in d.glob("*.png"):
                f.unlink()
            menu = ",".join(f"{first + 10 * i}:tab={t}" for i, t in enumerate(TABS))
            shots = ",".join(str(first + 10 * i + 5) for i in range(len(TABS)))
            cmd = base_cmd(a, fresh(out / f"{ctx}_{asp}.ini")) + [
                "--window", "1600x900" if wide else "1280x960", "--aspect", "wide" if wide else "4:3",
                "--menu-script", menu, "--shot-dir", str(d), "--shot", shots, "--frames", str(first + 10 * len(TABS) + 3)] + extra
            if script:
                cmd += ["--input-script", script]
            print("run", ctx, asp, flush=True)
            subprocess.run(cmd, env=env_for(env), capture_output=True, text=True)
    cell_h = 330
    for i, tab in enumerate(TABS):
        tiles = []
        for ctx in contexts:
            for asp in aspects:
                p = out / f"{ctx}_{asp}" / f"frame_{FIRST_FRAME[ctx] + 10 * i + 5:05d}.png"
                if p.exists():
                    im = Image.open(p).convert("RGB")
                    im = im.resize((int(im.width * cell_h / im.height), cell_h), Image.LANCZOS)
                    ImageDraw.Draw(im).text((4, cell_h - 14), f"{ctx} {'16:9' if asp == '169' else '4:3'}", fill=(255, 255, 255))
                    tiles.append((ctx, asp, im))
        if tiles:
            cw = max(t[2].width for t in tiles) + 6
            sheet = Image.new("RGB", (cw * len(aspects) + 6, (cell_h + 6) * len(contexts) + 6), (20, 20, 24))
            for ctx, asp, im in tiles:
                sheet.paste(im, (6 + aspects.index(asp) * cw, 6 + contexts.index(ctx) * (cell_h + 6)))
            sheet.save(out / f"sheet_{tab}.png")
            print("sheet", out / f"sheet_{tab}.png")


# ---- hud ----------------------------------------------------------------------------------------------------------------

def cmd_hud(a):
    import numpy as np
    from PIL import Image

    out = Path(a.out)

    def run(name, size, aspect, menu):
        d = out / name
        d.mkdir(parents=True, exist_ok=True)
        for f in d.glob("*.png"):
            f.unlink()
        cmd = base_cmd(a, fresh(out / f"{name}.ini")) + ["--window", size, "--aspect", aspect, "--input-script", "400:START,480:A",
                                                          "--shot-dir", str(d), "--shot", "560", "--frames", "562"]
        if menu:
            cmd += ["--menu-script", menu]
        subprocess.run(cmd, env=env_for(), capture_output=True, text=True)
        return np.asarray(Image.open(d / "frame_00560.png").convert("RGB")).astype(int)

    bad = 0
    for size, aspect in (("1600x900", "wide"), ("1280x960", "4:3")):
        tag = aspect.replace(":", "")
        ref = run(f"ref_{tag}", size, aspect, None)
        closed = run(f"closed_{tag}", size, aspect, "500:tab=graphics,530:close")
        opened = run(f"open_{tag}", size, aspect, "500:tab=graphics")
        n_closed = int((np.abs(ref - closed).sum(axis=2) > 0).sum())
        h, w, _ = ref.shape
        mask = np.ones((h, w), bool)
        k = h / 900.0
        mask[: int(40 * k), :] = False                    # the menu bar
        mask[: int(660 * k), : int(780 * k)] = False      # the settings window
        n_open = int(((np.abs(ref - opened).sum(axis=2) > 0) & mask).sum())
        print(f"{size} {aspect}: opened and closed again vs never opened: {n_closed} differing pixels; "
              f"open vs never opened outside the menu ({int(mask.sum())} pixels): {n_open}")
        bad += n_closed + n_open
    sys.exit(1 if bad else 0)


# ---- audio --------------------------------------------------------------------------------------------------------------

def cmd_audio(a):
    import numpy as np

    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    script = "150:START/3,400:START/3,480:A/3,560:A/3"  # the jingle (music), then two "decide" one-shots (sound effects)

    def dump(exe, name, extra=()):
        wav = fresh(out / f"{name}.wav")
        cmd = [exe, "--disc", a.disc, "--card-dir", a.card_dir, "--settings", str(fresh(out / f"{name}.ini")), "--mute", "--audio-wav",
               str(wav), "--input-script", script, "--frames", "760", "--log-every", "0", *extra]
        subprocess.run(cmd, env=env_for(), capture_output=True, text=True)
        with wave.open(str(wav), "rb") as w:
            return wav, np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").reshape(-1, 2).astype(np.int64)

    def sha(p):
        return hashlib.sha1(Path(p).read_bytes()).hexdigest()

    rms = lambda x: float(np.sqrt((x.astype(np.float64) ** 2).mean()))
    new_wav, d0 = dump(a.exe, "new_default")
    ok = True
    if a.baseline_exe:
        base_wav, _ = dump(a.baseline_exe, "baseline")
        same = sha(base_wav) == sha(new_wav)
        print("default volumes identical to the baseline build:", same, sha(new_wav))
        ok &= same
    runs = {"music50": ["--set", "audio.music=50"], "music0": ["--set", "audio.music=0"], "sfx0": ["--set", "audio.sfx=0"],
            "master50": ["--set", "audio.master=50"], "mute": ["--set", "audio.mute=true"]}
    d = {k: dump(a.exe, k, v)[1] for k, v in runs.items()}
    n = min(len(d0), *(len(x) for x in d.values()))
    for k, x in d.items():
        print(f"rms {k:9s} {rms(x[:n]):9.1f}  ratio to default {rms(x[:n]) / rms(d0[:n]):.4f}")
    split = int(np.abs(d["music0"][:n] + d["sfx0"][:n] - d0[:n]).max())
    half = float(np.abs(d["master50"][:n] - d0[:n] * 0.5).max())
    print(f"max |music0 + sfx0 - default| = {split} LSB; max |master50 - default/2| = {half} LSB; mute peak {int(np.abs(d['mute']).max())}")
    ok &= split <= 1 and half <= 1.0 and int(np.abs(d["mute"]).max()) == 0
    sys.exit(0 if ok else 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=["shots", "hud", "audio"])
    ap.add_argument("--exe", required=True)
    ap.add_argument("--baseline-exe")
    ap.add_argument("--disc", required=True)
    ap.add_argument("--card-dir", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--contexts", default="title,map,battle")
    ap.add_argument("--aspects", default="43,169")
    a = ap.parse_args()
    {"shots": cmd_shots, "hud": cmd_hud, "audio": cmd_audio}[a.what](a)


if __name__ == "__main__":
    main()
