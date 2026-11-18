#!/usr/bin/env python3
"""Two programs in lockstep on 127.0.0.1 (online versus, lane OV2; docs/netcore.md "Loopback test").

    python tools/checks/net_loopback_test.py --exe <build>/yugioh_fk.exe --disc <image> --work <scratch dir> CASE [CASE ...]

Cases:
  plain    the same --start-battle battle in both, the host's side played by a scripted pad; the per-tick logs must be identical
  sim      the same with latency, jitter and loss on both sides (--net-sim)
  desync   the guest makes one extra HSD_Rand draw at a tick: both must stop with "out of step" at the next check (exit 4)
  kill     the guest is killed during the battle: the host must report the lost connection (exit 5)
Options: --frames N (default 3000), --turbo (unpaced: PORT_TURBO=1), --arena A (default 3), --sim lat=..,jitter=..,loss=..

Windows go to monitor 2 (the host at 2900,500, the guest at 2500,300) without taking the focus; both are muted, with their own card,
cache, settings and mods folders under --work. Only the processes this script started are stopped.
"""
import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

PORT = 47811
CODE = "TESTCODE"


def a_presses(start: int, end: int, every: int, extra: str = "") -> str:
    """A scripted pad that keeps pressing A (every command menu takes the first entry), with a few stick moves."""
    items = []
    for f in range(start, end, every):
        items.append(f"{f}:A/3")
        if (f // every) % 7 == 3:
            items.append(f"{f + 6}:DOWN/2")
    if extra:
        items.append(extra)
    return ",".join(items)


def launch(args, role: str, extra: list[str], script: str, env_extra: dict) -> tuple[subprocess.Popen, Path]:
    d = Path(args.work) / role
    for sub in ("card", "cache", "mods"):
        (d / sub).mkdir(parents=True, exist_ok=True)
    for f in ("net.log", "out.txt", "report.txt"):
        try:
            (d / f).unlink()
        except FileNotFoundError:
            pass
    env = dict(os.environ)
    env.update({
        "PORT_WINDOW_POS": "2900,500" if role == "host" else "2500,300",
        "SDL_WINDOW_ACTIVATE_WHEN_SHOWN": "0",
        "SDL_WINDOW_ACTIVATE_WHEN_RAISED": "0",
        "PORT_CACHE_DIR": str(d / "cache"),
    })
    if args.turbo:
        env["PORT_TURBO"] = "1"
    env.update(env_extra)
    cmd = [args.exe, "--disc", args.disc, "--windowed", "--mute", "--card-dir", str(d / "card"), "--settings", str(d / "yugioh_fk.ini"),
           "--mods-dir", str(d / "mods"), "--log-every", "0", "--frames", str(args.frames), "--start-battle", str(args.arena),
           "--net-code", CODE, "--net-log", str(d / "net.log"), "--net-report", str(d / "report.txt"), "--input-script", script] + extra
    out = open(d / "out.txt", "w")
    p = subprocess.Popen(cmd, env=env, stdout=out, stderr=subprocess.STDOUT, cwd=str(d))
    return p, d


def tail_net(d: Path) -> list[str]:
    try:
        return [l.rstrip() for l in open(d / "out.txt", encoding="utf-8", errors="replace") if l.startswith("[net]")]
    except FileNotFoundError:
        return []


def compare_logs(a: Path, b: Path) -> tuple[int, str]:
    """Number of identical tick lines, and the first difference ('' when none)."""
    la = open(a, encoding="utf-8").read().splitlines() if a.exists() else []
    lb = open(b, encoding="utf-8").read().splitlines() if b.exists() else []
    n = min(len(la), len(lb))
    for i in range(n):
        if la[i] != lb[i]:
            return i, f"line {i + 1}:\n  host  {la[i]}\n  guest {lb[i]}"
    if len(la) != len(lb):
        return n, f"lengths differ: host {len(la)} lines, guest {len(lb)}"
    return n, ""


def summary(d: Path) -> dict:
    s = {}
    for l in tail_net(d):
        m = re.search(r"input delay (\d+) ticks", l)
        if m:
            s["delay"] = int(m.group(1))
        m = re.search(r"round-trip ([\d.]+) ms, jitter ([\d.]+) ms", l)
        if m:
            s["rtt"] = float(m.group(1))
            s["jitter"] = float(m.group(2))
        m = re.search(r"lockstep: (\d+) ticks, (\d+) hash checks equal, (\d+) waits \((\d+) ms", l)
        if m:
            s["ticks"], s["checks"], s["waits"], s["wait_ms"] = map(int, m.groups())
        m = re.search(r"traffic: sent (\d+) bytes in (\d+) datagrams, received (\d+) bytes in (\d+)", l)
        if m:
            s["sent"], s["sent_n"], s["recv"], s["recv_n"] = map(int, m.groups())
        m = re.search(r"out of step at tick (\d+)", l)
        if m:
            s["desync"] = int(m.group(1))
    return s


def run_case(args, case: str) -> bool:
    print(f"== {case}")
    host_extra = ["--net-host", str(PORT), "--net-name", "Host", "--net-timeout", "4000"]
    guest_extra = ["--net-join", f"127.0.0.1:{PORT}", "--net-name", "Guest", "--net-timeout", "4000"]
    if case == "sim":
        host_extra += ["--net-sim", args.sim]
        guest_extra += ["--net-sim", args.sim]
    if case == "desync":
        guest_extra += ["--net-test-desync", str(args.desync_tick)]
    host_script = a_presses(240, args.frames, 25)
    guest_script = a_presses(250, args.frames, 31, "400:B+X/5")  # the guest's own pad: port 1 on both PCs
    t0 = time.time()
    host, hd = launch(args, "host", host_extra, host_script, {})
    time.sleep(1.0)
    guest, gd = launch(args, "guest", guest_extra, guest_script, {})
    ok = True
    if case == "kill":
        # wait until the guest is well into the battle, then kill it (only the process this script started)
        deadline = time.time() + 120
        while time.time() < deadline and guest.poll() is None:
            if (gd / "net.log").exists() and sum(1 for _ in open(gd / "net.log")) >= args.kill_at:
                break
            time.sleep(0.2)
        t_kill = time.time()
        guest.kill()
        guest.wait()
        rc_h = host.wait(timeout=120)
        t_end = time.time()
        hs = tail_net(hd)
        lost = [l for l in hs if "connection to" in l and "lost" in l]
        for l in hs:
            if "Waiting for" in l or "not responding" in l:
                print(f"  host: {l}")
        print(f"  guest killed at tick ~{args.kill_at}; host exit {rc_h} {t_end - t_kill:.1f} s later: {lost[-1] if lost else 'no report'}")
        ok = rc_h == 5 and bool(lost)
        print(f"  {'PASS' if ok else 'FAIL'} (run {t_end - t0:.0f} s)")
        return ok
    try:
        rc_h = host.wait(timeout=args.timeout)
        rc_g = guest.wait(timeout=60)
    except subprocess.TimeoutExpired:
        for p in (host, guest):
            if p.poll() is None:
                p.kill()
        print("  FAIL: timed out")
        return False
    t1 = time.time()
    hs, gs = summary(hd), summary(gd)
    same, diff = compare_logs(hd / "net.log", gd / "net.log")
    print(f"  exit host {rc_h} guest {rc_g}; {t1 - t0:.0f} s; ticks logged identical: {same}")
    print(f"  host:  {hs}")
    print(f"  guest: {gs}")
    if case == "desync":
        exp = (args.desync_tick // 30) * 30 + 29
        ok = rc_h == 4 and rc_g == 4 and hs.get("desync") == exp and gs.get("desync") == exp
        print(f"  expected both to stop at tick {exp} (exit 4): {'PASS' if ok else 'FAIL'}")
        if diff:
            print(f"  (the per-tick logs part at {diff.splitlines()[0]}: the extra draw)")
        return ok
    ok = rc_h == 0 and rc_g == 0 and diff == "" and same == args.frames and hs.get("checks", 0) >= args.frames // 30 - 1
    if diff:
        print(f"  first difference at {diff}")
    print(f"  {'PASS' if ok else 'FAIL'}")
    return ok


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--disc", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--frames", type=int, default=3000)
    ap.add_argument("--arena", type=int, default=3)
    ap.add_argument("--turbo", action="store_true")
    ap.add_argument("--sim", default="lat=50,jitter=20,loss=5")
    ap.add_argument("--desync-tick", type=int, default=1000)
    ap.add_argument("--kill-at", type=int, default=900)
    ap.add_argument("--timeout", type=int, default=900)
    ap.add_argument("cases", nargs="+", choices=["plain", "sim", "desync", "kill"])
    args = ap.parse_args()
    results = {c: run_case(args, c) for c in args.cases}
    print("== " + ", ".join(f"{c} {'PASS' if r else 'FAIL'}" for c, r in results.items()))
    return 0 if all(results.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
