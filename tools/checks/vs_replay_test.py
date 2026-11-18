"""The replay cases of tools/checks/vs_online_test.py (lane OV5, docs/versus-online.md "Replays"): replay, replay_tamper, replay_rotate, desync.

A series writes a replay on both sides (replays/ in each side's user folder); playbacks (--replay <file> --replay-quit) run with the
recorder's own settings file, mods folder and user folder, unpaced (PORT_TURBO) unless --paced, on monitor 2, muted, without the focus.
The file format is read and changed here as port_vs_replay.h describes it (records with zlib's CRC-32).
"""
from __future__ import annotations

import hashlib
import os
import re
import shutil
import struct
import subprocess
import time
import zlib
from pathlib import Path

from vs_proc_guard import guard  # the started programs end with this runner, even after a hard crash

HEADER = 16
T_INFO, T_MANIFEST, T_STAGE, T_ROUND, T_PADS, T_HASH = 1, 2, 3, 4, 5, 6


def records(data: bytes) -> list[tuple[int, bytes]]:
    assert data[:8] == b"FKREPLAY", "not a replay"
    at, out = HEADER, []
    while at + 3 <= len(data):
        t, n = data[at], data[at + 1] | data[at + 2] << 8
        if at + 3 + n + 4 > len(data):
            break
        out.append((t, data[at + 3:at + 3 + n]))
        at += 3 + n + 4
    return out


def build(data: bytes, recs: list[tuple[int, bytes]]) -> bytes:
    out = bytearray(data[:HEADER])
    for t, p in recs:
        h = bytes([t, len(p) & 0xFF, len(p) >> 8])
        out += h + p + struct.pack("<I", zlib.crc32(h + p) & 0xFFFFFFFF)
    return bytes(out)


def hash_ticks(path: Path) -> list[int]:
    return [struct.unpack_from("<I", p)[0] for t, p in records(path.read_bytes()) if t == T_HASH]


def written(text: str) -> list[str]:
    return re.findall(r"\[replay\] replay written: (.+?) \(\d+ ticks", text)


def boot_frame(text: str) -> int:
    m = re.search(r"\[replay\] recording .+ \(from lockstep tick 0, boot frame (\d+)\)", text)
    return int(m.group(1)) if m else 0


def verdict(text: str) -> str:
    m = re.findall(r"\[replay\] (replay OK: [^\n]*|The replay differs[^\n]*|Round \d+'s result differs[^\n]*|The replay has [^\n]*|refused: [^\n]*)",
                   text)
    return m[-1] if m else "no verdict"


class Play:
    """One playback of a replay, with the recorder's settings, mods and user folder."""

    def __init__(self, run, role: str, replay: Path, tag: str, pos: str, env_extra: dict | None = None, user: Path | None = None):
        args = run.args
        self.log = run.dir / f"play_{tag}.log"
        card = run.dir / f"card_play_{tag}"
        card.mkdir(parents=True, exist_ok=True)
        env = dict(os.environ)
        env.update({"PORT_WINDOW_POS": pos, "SDL_WINDOW_ACTIVATE_WHEN_SHOWN": "0", "SDL_WINDOW_ACTIVATE_WHEN_RAISED": "0",
                    "PORT_CACHE_DIR": str(run.dir / f"cache_{role}"), "PORT_DATA_DIR": str(user or Path(args.work) / f"user_{role}"),
                    "PORT_NO_DIALOG": "1", "PORT_WINDOW_MINIMIZED": getattr(args, "window_env", "1")})
        if not args.paced:
            env["PORT_TURBO"] = "1"
        else:
            env.pop("PORT_TURBO", None)
        env.pop("PORT_REPLAY_FF", None)
        env.pop("PORT_REPLAY_START_FRAME", None)
        env.update(env_extra or {})
        cmd = [args.exe, "--replay", str(replay), "--replay-quit", "--windowed", "--mute", "--card-dir", str(card), "--settings",
               str(run.dir / f"{role}.ini"), "--disc", args.disc, "--mods-dir", str(run.dir / f"mods_{role}")]
        if args.shots:
            shots = Path(args.shots) / run.case / f"play_{tag}"
            shots.mkdir(parents=True, exist_ok=True)
            cmd += ["--replay-shots", str(shots)]
        self.f = open(self.log, "w", encoding="utf-8", errors="replace")
        self.p = guard(subprocess.Popen(cmd, stdout=self.f, stderr=subprocess.STDOUT, cwd=str(run.dir), env=env))
        self.tag = tag
        print(f"  [{run.case}] playback {tag} started (process {self.p.pid})")

    def wait(self, timeout: float) -> tuple[int, str]:
        try:
            code = self.p.wait(timeout)
        except subprocess.TimeoutExpired:
            self.p.kill()  # only the process this script started
            code = -1
        self.f.close()
        return code, self.log.read_text(encoding="utf-8", errors="replace")


def play_all(run, specs: list[tuple], timeout: float) -> dict[str, tuple[int, str]]:
    """specs: (role, replay, tag, env_extra); two at a time (monitor 2's two positions)."""
    out = {}
    pos = ["2080,100", "2500,300"]
    for i in range(0, len(specs), 2):
        plays = [Play(run, s[0], s[1], s[2], pos[k], s[3] if len(s) > 3 else None, s[4] if len(s) > 4 else None)
                 for k, s in enumerate(specs[i:i + 2])]
        for p in plays:
            out[p.tag] = p.wait(timeout)
    return out


def ok_line(text: str) -> tuple[int, int] | None:
    m = re.search(r"\[replay\] replay OK: (\d+) rounds, (\d+) hash checks equal", text)
    return (int(m.group(1)), int(m.group(2))) if m else None


def round_hashes(text: str, playback: bool) -> list[str]:
    if playback:
        return re.findall(r"\[replay\] round \d+: the same result as recorded \([^)]*\) and state hash ([0-9A-F]+)", text)
    return re.findall(r"\[vso\] round \d+: both games have the same result \([^)]*\) and state hash ([0-9A-F]+)", text)


def case_replay(vot, args, port) -> bool:
    run = vot.Run(args, "replay", port)
    vs = vot.write(run.dir / "rules.vs", vot.session_text(vot.RULES_BO3, vot.TEAM_H, vot.TEAM_G))
    run.start("host", run.auto("host", {"session": vs, "computer": "1", "change_after": "1", "change_team": "1@35; 10@35+5, 8@30, 3@30",
                                        "save_replay": "1"}))
    if not run.wait_line("host", r"\[vso\] hosting on port", 120):
        run.wait_all(5)
        return vot.report(run, False, ["the host did not start hosting"])
    run.start("guest", run.auto("guest", {"session": vs, "computer": "1"}))
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    rh, rg = vot.results(th), vot.results(tg)
    wh, wg = written(th), written(tg)
    notes = [f"exit codes {codes}", f"rounds compared: host {len(rh)}, guest {len(rg)}", f"host: {vot.hash_checks(th)}",
             f"replays: host {wh}, guest {wg}"]
    if codes != {"host": 0, "guest": 0} or not rh or rh != rg or len(wh) != 1 or len(wg) != 1:
        return vot.report(run, False, notes)
    host_file, guest_file = Path(wh[0]), Path(wg[0])
    saved = "saved" in host_file.parts and "replay saved:" in th
    sizes = {k: p.stat().st_size for k, p in (("host", host_file), ("guest", guest_file))}
    ticks = int(re.search(r"\[replay\] replay written: .+? \((\d+) ticks", th).group(1))
    hashes = len(hash_ticks(host_file))
    notes += [f"host's replay saved (moved to replays/saved/ during the end screen): {saved}",
              f"sizes: {sizes} bytes for {ticks} ticks ({sizes['host'] / (ticks / 30.0):.0f} bytes per second of play)",
              f"recorded boot frames at tick 0: host {boot_frame(th)}, guest {boot_frame(tg)}"]
    start_late = boot_frame(th) + 900
    res = play_all(run, [("host", host_file, "host"), ("guest", guest_file, "guest"),
                         ("host", host_file, "host_ff", {"PORT_REPLAY_FF": "1"}),
                         ("guest", guest_file, "guest_late", {"PORT_REPLAY_START_FRAME": str(start_late)}),
                         # VSCAM: the viewer moves the free camera all through (it stays, a playback's rule): still hash-checked
                         ("host", host_file, "host_cam", {"PORT_VS_CAM_TEST": "hold"})], 1200)
    ok = saved
    want_rounds = [h for _, _, h in rh]
    for tag, (code, text) in res.items():
        line = ok_line(text)
        rhp = round_hashes(text, True)
        start = re.search(r"\[replay\] playing from boot frame (\d+)", text)
        good = code == 0 and line is not None and line[0] == len(rh) and line[1] == len(hash_ticks(guest_file if "guest" in tag else host_file))
        good = good and rhp == want_rounds
        moved = [int(n) for n in re.findall(r"\[vscam\] battle over: the view moved on (\d+) ticks", text)]
        if tag == "host_cam":
            good = good and len(moved) >= len(rh) and all(n > 0 for n in moved)
            notes.append(f"playback host_cam: the free camera moved on {moved} ticks per battle")
        ok = ok and good
        notes.append(f"playback {tag}: exit {code}, {verdict(text)}; from boot frame {start.group(1) if start else '?'}; "
                     f"round hashes {'equal to the series' if rhp == want_rounds else rhp}")
    notes.append(f"hash records: host file {hashes}, guest file {len(hash_ticks(guest_file))}")
    return vot.report(run, bool(ok), notes)


def short_session(vot, args, run, host_extra: dict | None = None, guest_extra: dict | None = None, guest_args: list[str] | None = None,
                  user: Path | None = None, rules: str = "format = single\narena = 5\nstalemate_cap = 2\n") -> tuple[dict, str, str]:
    vs = vot.write(run.dir / "rules.vs", vot.session_text(rules, vot.TEAM_H, vot.TEAM_G))
    env_h = {"PORT_DATA_DIR": str(user / "user_host")} if user else None
    env_g = {"PORT_DATA_DIR": str(user / "user_guest")} if user else None
    if user:
        env_h["PORT_VERSUS_REPLAYS_KEPT"] = env_g["PORT_VERSUS_REPLAYS_KEPT"] = "2"
    run.start("host", run.auto("host", {"session": vs, "computer": "1", **(host_extra or {})}), env_extra=env_h)
    if not run.wait_line("host", r"\[vso\] hosting on port", 120):
        run.wait_all(5)
        return {"host": -1}, run.text("host"), ""
    run.start("guest", run.auto("guest", {"session": vs, "computer": "1", **(guest_extra or {})}), extra=guest_args, env_extra=env_g)
    codes = run.wait_all(args.timeout)
    return codes, run.text("host"), run.text("guest")


def case_replay_tamper(vot, args, port) -> bool:
    run = vot.Run(args, "replay_tamper", port)
    codes, th, tg = short_session(vot, args, run)
    wh = written(th)
    notes = [f"exit codes {codes}", f"replay: {wh}"]
    if codes != {"host": 0, "guest": 0} or len(wh) != 1:
        return vot.report(run, False, notes)
    src = Path(wh[0])
    data = src.read_bytes()
    recs = records(data)
    tdir = run.dir / "tampered"
    tdir.mkdir(exist_ok=True)

    def variant(name: str, change) -> Path:
        r2 = [(t, change(t, p)) for t, p in recs]
        out = tdir / f"{name}.fkreplay"
        out.write_bytes(build(data, r2))
        return out

    # 1. one state hash changed (record 20 of the hashes): the playback must name exactly that tick
    hashes = [i for i, (t, _) in enumerate(recs) if t == T_HASH]
    k = hashes[min(20, len(hashes) - 1)]
    k_tick = struct.unpack_from("<I", recs[k][1])[0]
    f_hash = variant("hash", lambda t, p: p if t != T_HASH or struct.unpack_from("<I", p)[0] != k_tick else
                     p[:4] + struct.pack("<Q", struct.unpack_from("<Q", p, 4)[0] ^ 0xFF) + p[12:])

    # 2. the series' seed in the first session record: the rolls differ from round 1's start
    def seed_change(t, p):
        if t != T_STAGE or p[6] != 1:
            return p
        n = struct.unpack_from("<H", p, 12)[0]
        text = p[14:14 + n].decode()
        m = re.search(r"seed = 0x([0-9A-Fa-f]+)", text)
        old = m.group(1)
        new = format((int(old, 16) ^ 0x5A5A) & 0xFFFFFFFF, "0%dX" % len(old))
        text = text.replace("seed = 0x" + old, "seed = 0x" + new, 1)
        b = text.encode()
        return p[:12] + struct.pack("<H", len(b)) + b + p[14 + n:]
    f_seed = variant("seed", seed_change)

    # 3. another build
    def build_change(t, p):
        if t != T_INFO:
            return p
        n = p[16]
        return p[:16] + bytes([len(b"0000000")]) + b"0000000" + p[17 + n:]
    f_build = variant("build", build_change)

    # 4. another game: the manifest's effects.mode setting (its own end line made to fit again)
    def manifest_change(t, p):
        if t != T_MANIFEST:
            return p
        lines = p.decode().split("\n")
        for i, l in enumerate(lines):
            if l.startswith("setting\teffects.mode\t"):
                f = l.split("\t")
                f[3] = "stub" if f[3] != "stub" else "full"
                lines[i] = "\t".join(f)
        body = "\n".join(l for l in lines if l and not l.startswith("end\t")) + "\n"
        return (body + "end\t" + hashlib.sha256(body.encode()).hexdigest() + "\n").encode()
    f_game = variant("game", manifest_change)

    # 5. a damaged byte (the record's check fails)
    f_damaged = tdir / "damaged.fkreplay"
    bad = bytearray(data)
    bad[HEADER + 40] ^= 0x10
    f_damaged.write_bytes(bytes(bad))

    res = play_all(run, [("host", src, "original"), ("host", f_hash, "hash"), ("host", f_seed, "seed"), ("host", f_build, "build"),
                         ("host", f_game, "game"), ("host", f_damaged, "damaged")], 900)
    v = {k: verdict(t) for k, (c, t) in res.items()}
    c = {k: c for k, (c, t) in res.items()}
    diff_tick = re.search(r"differs at tick (\d+)", v["hash"])
    ok = (c["original"] == 0 and v["original"].startswith("replay OK") and c["hash"] == 4 and diff_tick is not None and
          int(diff_tick.group(1)) == k_tick and c["seed"] == 4 and "differs at tick" in v["seed"] and c["build"] == 2 and
          "another build" in v["build"] and c["game"] == 2 and "another game" in v["game"] and c["damaged"] == 2 and "damaged" in v["damaged"])
    notes += [f"the changed hash was tick {k_tick}"] + [f"{k}: exit {c[k]}, {v[k]}" for k in res]
    seed_parts = re.findall(r"\[replay\]   (recorded|playback): ([^\n]*)", res["seed"][1])
    notes += [f"seed: {a}: {b}" for a, b in seed_parts]
    return vot.report(run, bool(ok), notes)


def case_replay_rotate(vot, args, port) -> bool:
    run = vot.Run(args, "replay_rotate", port)
    users = run.dir / "users"
    if users.exists():
        shutil.rmtree(users)
    notes = ["versus.replays_kept = 2 (PORT_VERSUS_REPLAYS_KEPT); 4 sessions; the host saves session 1's replay"]
    names: dict[str, list[str]] = {"host": [], "guest": []}
    ok = True
    for n in range(1, 5):
        codes, th, tg = short_session(vot, args, run, host_extra={"save_replay": "1"} if n == 1 else None, user=users,
                                      rules="format = single\narena = 5\nstalemate_cap = 1\n")
        for role, text in (("host", th), ("guest", tg)):
            w = written(text)
            names[role] += [Path(x).name for x in w]
        ok = ok and codes == {"host": 0, "guest": 0}
        notes.append(f"session {n}: exit codes {codes}; deleted: {re.findall(r'deleted the old replay ([^(]+) ', th + tg)}")
        time.sleep(1.5)  # a new second: the names hold the time
    left = {r: sorted(p.name for p in (users / f"user_{r}" / "replays").glob("*.fkreplay")) for r in ("host", "guest")}
    saved = sorted(p.name for p in (users / "user_host" / "replays" / "saved").glob("*.fkreplay"))
    ok = (ok and len(names["host"]) == 4 and left["host"] == sorted(names["host"][2:]) and left["guest"] == sorted(names["guest"][2:]) and
          saved == [names["host"][0]])
    notes += [f"recorded: {names}", f"left in replays/: {left}", f"host's replays/saved/: {saved}"]
    return vot.report(run, bool(ok), notes)


def case_desync(vot, args, port) -> bool:
    run = vot.Run(args, "desync", port)
    codes, th, tg = short_session(vot, args, run, host_extra={"expect_closed": "1"}, guest_extra={"expect_closed": "1"},
                                  guest_args=["--net-test-desync", "400"], rules="format = single\narena = 3\nstalemate_cap = 30\n")
    notes = [f"exit codes {codes}"]
    reports = {r: re.findall(r"\[replay\] desync report written: ([^\n]+)", t) for r, t in (("host", th), ("guest", tg))}
    closed = {r: re.findall(r"\[vso\] closed: ([^\n]*)", t) for r, t in (("host", th), ("guest", tg))}
    wh, wg = written(th), written(tg)
    notes += [f"closed: {closed}", f"reports: {reports}", f"replays: host {wh}, guest {wg}"]
    ok = codes == {"host": 0, "guest": 0} and all(len(reports[r]) == 1 and Path(reports[r][0]).is_file() for r in reports)
    ok = ok and len(wh) == 1 and len(wg) == 1
    if not ok:
        return vot.report(run, False, notes)
    for r in ("host", "guest"):
        text = Path(reports[r][0]).read_text(encoding="utf-8", errors="replace")
        head = [l for l in text.splitlines() if "out of step" in l or "hash" in l][:5]
        notes += [f"{r}'s report: {l}" for l in head]
        ok = ok and "out of step at tick" in text and "inputs (tick" in text
    tick = re.search(r"out of step at tick (\d+)", Path(reports["host"][0]).read_text(encoding="utf-8", errors="replace"))
    res = play_all(run, [("host", Path(wh[0]), "host"), ("guest", Path(wg[0]), "guest")], 900)
    vh, vg = verdict(res["host"][1]), verdict(res["guest"][1])
    gt = re.search(r"differs at tick (\d+)", vg)
    ok = ok and res["host"][0] == 0 and vh.startswith("replay OK") and res["guest"][0] == 4 and gt is not None and tick is not None and \
        gt.group(1) == tick.group(1)
    notes += [f"playback of the host's replay: exit {res['host'][0]}, {vh}",
              f"playback of the guest's replay (the side with the extra draw): exit {res['guest'][0]}, {vg}"]
    return vot.report(run, bool(ok), notes)
