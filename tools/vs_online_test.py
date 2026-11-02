#!/usr/bin/env python3
"""Online versus, end to end: two programs on 127.0.0.1 run the lobby with --vs-auto (docs/versus-online.md, "Test hooks").

    python tools/vs_online_test.py --exe <build>/yugioh_fk.exe --disc <image> --work <scratch> [--shots <dir>] [--paced] [--seeds X,Y,...] CASE...

Cases: series, mismatch, leave_rules, disconnect, stall, turn_timer (or all). Each case starts the host, waits until it listens, starts
the guest, and checks both logs: the same round results and state hashes on both, the expected end. The windows go to monitor 2
(PORT_WINDOW_POS), never take the focus, and are muted; every folder the programs write is under --work. Only the programs this
script started are ever stopped.
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

POS = {"host": "2080,100", "guest": "2500,300"}


def session_text(rules: str, team_host: str, team_guest: str) -> str:
    return (f"version = 1\nseed = 1\n{rules}\n"
            f"[player.1]\nname = Host\ncontroller = computer\nteam = {team_host}\n"
            f"[player.2]\nname = Guest\ncontroller = computer\nteam = {team_guest}\n")


def write(path: Path, text: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


class Run:
    def __init__(self, args, case: str, port: int):
        self.args = args
        self.case = case
        self.port = port
        self.dir = Path(args.work) / case
        self.dir.mkdir(parents=True, exist_ok=True)
        self.procs: dict[str, subprocess.Popen] = {}
        self.logs: dict[str, Path] = {}

    def auto(self, role: str, lines: dict) -> Path:
        base = {"role": "host" if role == "host" else "join", "port": str(self.port), "code": "TEST-CODE",
                "name": "Alice" if role == "host" else "Bob", "turbo": "0" if self.args.paced else "1"}
        if self.args.seeds:
            base["seeds"] = self.args.seeds  # replay a logged run's per-stage seeds (both sides)
        if self.args.shots:
            base["shots"] = str(Path(self.args.shots) / self.case)
            Path(base["shots"]).mkdir(parents=True, exist_ok=True)
        base.update(lines)
        return write(self.dir / f"{role}.auto", "".join(f"{k} = {v}\n" for k, v in base.items()))

    def start(self, role: str, auto: Path, extra: list[str] | None = None):
        side = Path(self.args.work) / f"user_{role}"  # kept across cases: the disc's hash is cached there
        for d in (side, self.dir / f"card_{role}", self.dir / f"cache_{role}"):
            d.mkdir(parents=True, exist_ok=True)
        env = dict(os.environ)
        env.update({"PORT_WINDOW_POS": POS[role], "SDL_WINDOW_ACTIVATE_WHEN_SHOWN": "0", "SDL_WINDOW_ACTIVATE_WHEN_RAISED": "0",
                    "PORT_CACHE_DIR": str(self.dir / f"cache_{role}"), "PORT_USER_DIR": str(side), "PORT_NO_DIALOG": "1"})
        if not self.args.paced:
            env["PORT_TURBO"] = "1"
        else:
            env.pop("PORT_TURBO", None)
        cmd = [self.args.exe, "--vs-auto", str(auto), "--windowed", "--mute", "--card-dir", str(self.dir / f"card_{role}"),
               "--settings", str(self.dir / f"{role}.ini"), "--disc", self.args.disc,
               "--mods-dir", str(self.dir / f"mods_{role}")] + (extra or [])
        (self.dir / f"mods_{role}").mkdir(parents=True, exist_ok=True)
        log = self.dir / f"{role}.log"
        self.logs[role] = log
        f = open(log, "w", encoding="utf-8", errors="replace")
        self.procs[role] = subprocess.Popen(cmd, stdout=f, stderr=subprocess.STDOUT, cwd=str(self.dir), env=env)
        print(f"  [{self.case}] {role} started (process {self.procs[role].pid})")

    def text(self, role: str) -> str:
        try:
            return self.logs[role].read_text(encoding="utf-8", errors="replace")
        except OSError:
            return ""

    def wait_line(self, role: str, pattern: str, timeout: float) -> bool:
        end = time.time() + timeout
        while time.time() < end:
            if re.search(pattern, self.text(role)):
                return True
            if self.procs[role].poll() is not None:
                return bool(re.search(pattern, self.text(role)))
            time.sleep(0.25)
        return False

    def wait_all(self, timeout: float) -> dict[str, int]:
        end = time.time() + timeout
        codes = {}
        for role, p in self.procs.items():
            try:
                codes[role] = p.wait(max(1.0, end - time.time()))
            except subprocess.TimeoutExpired:
                print(f"  [{self.case}] {role} did not end in time: stopped ({self.where(role)})")
                p.kill()  # only the processes this script started
                codes[role] = -1
        return codes

    def where(self, role: str) -> str:
        """Where a stopped side was: its last round start and battle-state line. A round still running when --timeout ends is not a
        hung battle (a 7,000-tick round with screenshots takes about 50 s); the [port] frame counter counts from the boot, not the round."""
        t = self.text(role)
        rs = re.findall(r"\[vso\] round starts at lockstep tick (\d+)", t)
        bl = re.findall(r"\[vso\] battle at tick (\d+): ([^\n]*)", t)
        if not rs:
            return "no round started"
        if not bl or int(bl[-1][0]) < int(rs[-1]):
            return f"round {len(rs)} started at lockstep tick {rs[-1]}"
        return f"round {len(rs)}, {int(bl[-1][0]) - int(rs[-1])} ticks in: {bl[-1][1]}"

    def kill(self, role: str):
        p = self.procs[role]
        if p.poll() is None:
            p.kill()
            p.wait(10)


def results(text: str) -> list[str]:
    return re.findall(r"\[vso\] round (\d+): both games have the same result \(([^)]*)\) and state hash ([0-9A-F]+)", text)


def series_line(text: str) -> str:
    m = re.findall(r"\[versus\] series over: ([^\n]*)", text)
    return m[-1] if m else ""


def hash_checks(text: str) -> str:
    m = re.findall(r"\[net\] lockstep: (\d+) ticks, (\d+) hash checks equal", text)
    return f"{m[-1][1]} hash checks equal over {m[-1][0]} ticks" if m else "no lockstep line"


def report(run: Run, ok: bool, notes: list[str]) -> bool:
    print(f"{'PASS' if ok else 'FAIL'} {run.case}")
    for n in notes:
        print(f"    {n}")
    return ok


RULES_BO3 = "format = best_of 3\nlevels = cap 40\ncards = 2\nchanges = both\narena = 3, 5\narena_order = rotate\ntime = evening\nstalemate_cap = 6\n"
TEAM_H = "1@30; 1@30+5, 8@30, 3@30"
TEAM_G = "2@30; 4@30, 5@30+9, 6@30"


def case_series(args, port) -> bool:
    run = Run(args, "series", port)
    vs = write(run.dir / "rules.vs", session_text(RULES_BO3, TEAM_H, TEAM_G))
    run.start("host", run.auto("host", {"session": vs, "computer": "1", "change_after": "1", "change_team": "1@35; 10@35+5, 8@30, 3@30",
                                        "rematch": str(args.rematch)}))
    if not run.wait_line("host", r"\[vso\] hosting on port", 120):
        run.wait_all(5)
        return report(run, False, ["the host did not start hosting"])
    run.start("guest", run.auto("guest", {"session": vs, "computer": "1", "rematch": str(args.rematch)}))
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    rh, rg = results(th), results(tg)
    ok = codes == {"host": 0, "guest": 0} and rh and rh == rg and series_line(th) == series_line(tg) != ""
    changed = "changing the team after round 1" in th
    ok = ok and changed and "rules accepted" in tg and "locked in" in th
    notes = [f"exit codes {codes}", f"rounds compared: host {len(rh)}, guest {len(rg)}"]
    notes += [f"round {r[0]}: {r[1]}, hash {r[2]}" for r in rh]
    notes += [f"series (host): {series_line(th)}", f"series (guest): {series_line(tg)}", f"host: {hash_checks(th)}",
              f"guest: {hash_checks(tg)}", f"between-rounds change by the host: {changed}"]
    return report(run, bool(ok), notes)


def case_mismatch(args, port) -> bool:
    run = Run(args, "mismatch", port)
    vs = write(run.dir / "rules.vs", session_text("", TEAM_H, TEAM_G))
    write(run.dir / "mods_guest" / "Throwaway" / "mod.ini", "name = Throwaway\nversion = 1\ndescription = only on the guest's side\n")
    write(run.dir / "mods_guest" / "Throwaway" / "readme.txt", "a file so the mod has content\n")
    run.start("host", run.auto("host", {"session": vs, "computer": "1", "expect_closed": "1"}))
    if not run.wait_line("host", r"\[vso\] hosting on port", 120):
        run.wait_all(5)
        return report(run, False, ["the host did not start hosting"])
    run.start("guest", run.auto("guest", {"session": vs, "computer": "1", "expect_closed": "1"}))
    codes = run.wait_all(240)
    th, tg = run.text("host"), run.text("guest")
    differ = "the games differ" in th and "the games differ" in tg
    mod_line = [l for l in th.splitlines() if "[vso]   " in l]
    ok = codes == {"host": 0, "guest": 0} and differ and "rules offered" not in th
    return report(run, ok, [f"exit codes {codes}", f"both see the difference: {differ}"] + mod_line[:4])


def case_leave_rules(args, port) -> bool:
    run = Run(args, "leave_rules", port)
    vs = write(run.dir / "rules.vs", session_text("", TEAM_H, TEAM_G))
    run.start("host", run.auto("host", {"session": vs, "computer": "1", "expect_closed": "1"}))
    if not run.wait_line("host", r"\[vso\] hosting on port", 120):
        run.wait_all(5)
        return report(run, False, ["the host did not start hosting"])
    run.start("guest", run.auto("guest", {"session": vs, "computer": "1", "leave": "rules"}))
    codes = run.wait_all(240)
    th, tg = run.text("host"), run.text("guest")
    left = re.search(r"\[vso\] closed: ([^\n]*)", th)
    ok = codes == {"host": 0, "guest": 0} and "leaving the session" in tg and left is not None and "lockstep starts" not in th
    return report(run, ok, [f"exit codes {codes}", f"host: {left.group(1) if left else 'no closed line'}"])


def case_disconnect(args, port) -> bool:
    run = Run(args, "disconnect", port)
    vs = write(run.dir / "rules.vs", session_text("format = best_of 3\narena = 3\nstalemate_cap = 30\n", TEAM_H, TEAM_G))
    run.start("host", run.auto("host", {"session": vs, "computer": "1", "timeout": "4000"}))
    if not run.wait_line("host", r"\[vso\] hosting on port", 120):
        run.wait_all(5)
        return report(run, False, ["the host did not start hosting"])
    run.start("guest", run.auto("guest", {"session": vs, "computer": "1", "timeout": "4000"}))
    if not run.wait_line("guest", r"\[versus\] round 1 starts", 240):
        run.kill("guest")
        run.wait_all(5)
        return report(run, False, ["round 1 did not start"])
    time.sleep(20 if args.paced else 8)  # into the battle
    t_kill = time.time()
    run.kill("guest")
    print(f"  [disconnect] the guest was stopped (its process only) during round 1")
    codes = run.wait_all(240)
    th = run.text("host")
    win = re.search(r"\[vso\] ([^\n]*you win the series[^\n]*)", th)
    ok = codes.get("host") == 0 and win is not None and "player 2 forfeits" in th
    return report(run, ok, [f"host exit {codes.get('host')}", f"host: {win.group(1) if win else 'no forfeit line'}",
                            f"host: {series_line(th)}", f"{time.time() - t_kill:.0f} s from the kill to the host's end"])


def case_stall(args, port) -> bool:
    run = Run(args, "stall", port)
    vs = write(run.dir / "rules.vs", session_text("format = single\narena = 5\nstalemate_cap = 3\n", TEAM_H, TEAM_G))
    run.start("host", run.auto("host", {"session": vs, "computer": "1"}))
    if not run.wait_line("host", r"\[vso\] hosting on port", 120):
        run.wait_all(5)
        return report(run, False, ["the host did not start hosting"])
    run.start("guest", run.auto("guest", {"session": vs, "computer": "1", "stall_tick": "400", "stall_ms": "4000"}))
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    rh, rg = results(th), results(tg)
    waits = re.findall(r"\[net\] lockstep: \d+ ticks, \d+ hash checks equal, (\d+) waits \((\d+) ms", th)
    ok = codes == {"host": 0, "guest": 0} and rh and rh == rg and "this side stops for" in tg and waits and int(waits[-1][1]) >= 3000
    return report(run, ok, [f"exit codes {codes}", f"host waits: {waits[-1] if waits else '?'} (count, ms)",
                            f"results equal: {rh == rg} {rh}", f"host: {hash_checks(th)}"])


def case_turn_timer(args, port) -> bool:
    run = Run(args, "turn_timer", port)
    rules = "format = single\narena = 3\nturn_time = 2\nstalemate_cap = 2\ndraw_replays = 1\n"
    vs = write(run.dir / "rules.vs", session_text(rules, TEAM_H, TEAM_G))
    run.start("host", run.auto("host", {"session": vs, "computer": "0"}))
    if not run.wait_line("host", r"\[vso\] hosting on port", 120):
        run.wait_all(5)
        return report(run, False, ["the host did not start hosting"])
    run.start("guest", run.auto("guest", {"session": vs, "computer": "0"}))
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    rh, rg = results(th), results(tg)
    timeouts = len(re.findall(r"turn time \(2 s\) is up", th))
    replayed = "played again" in th
    ok = codes == {"host": 0, "guest": 0} and rh and rh == rg and timeouts > 0
    return report(run, ok, [f"exit codes {codes}", f"turn timeouts (host log): {timeouts}", f"a draw replayed: {replayed}",
                            f"results equal: {rh == rg} {rh}", f"series: {series_line(th)}", f"host: {hash_checks(th)}"])


CASES = {"series": case_series, "mismatch": case_mismatch, "leave_rules": case_leave_rules, "disconnect": case_disconnect,
         "stall": case_stall, "turn_timer": case_turn_timer}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--disc", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--shots", default="")
    ap.add_argument("--paced", action="store_true", help="real time (default: PORT_TURBO, unpaced lockstep)")
    ap.add_argument("--timeout", type=float, default=1500)
    ap.add_argument("--rematch", type=int, default=0)
    ap.add_argument("--port", type=int, default=47821)
    ap.add_argument("--seeds", default="", help="hex seeds of stages 1, 2, ... from a logged run ('[vso] stage N: the seed is X')")
    ap.add_argument("cases", nargs="+")
    args = ap.parse_args()
    names = list(CASES) if args.cases == ["all"] else args.cases
    failed = 0
    for i, name in enumerate(names):
        t0 = time.time()
        ok = CASES[name](args, args.port + i)
        print(f"    ({time.time() - t0:.0f} s)")
        failed += not ok
    print(f"{len(names) - failed} of {len(names)} cases passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
