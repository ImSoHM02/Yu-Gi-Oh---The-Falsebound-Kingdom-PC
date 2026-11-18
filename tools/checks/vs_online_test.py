#!/usr/bin/env python3
"""Online versus, end to end: two programs on 127.0.0.1 run the lobby with --vs-auto (docs/versus-online.md, "Test hooks").

    python tools/checks/vs_online_test.py --exe <build>/yugioh_fk.exe --disc <image> --work <scratch> [--shots <dir>] [--paced] [--seeds X,Y,...] CASE...

Cases: series, mismatch, leave_rules, disconnect, stall, turn_timer, claim, keep_waiting, claim_between, freeze, upnp, forfeit_submenu,
guest_pad, leave_battle, view, and OV5's replay, replay_tamper, replay_rotate, desync (tools/checks/vs_replay_test.py), menu_focus (or all). --pos X1,Y1,X2,Y2 moves the two windows. Each case starts the host, waits until it listens, starts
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

from vs_proc_guard import guard  # the started programs end with this runner, even after a hard crash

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

    def start(self, role: str, auto: Path, extra: list[str] | None = None, env_extra: dict | None = None):
        side = Path(self.args.work) / f"user_{role}"  # kept across cases: the disc's hash is cached there
        for d in (side, self.dir / f"card_{role}", self.dir / f"cache_{role}"):
            d.mkdir(parents=True, exist_ok=True)
        env = dict(os.environ)
        env.update({"PORT_WINDOW_POS": POS[role], "SDL_WINDOW_ACTIVATE_WHEN_SHOWN": "0", "SDL_WINDOW_ACTIVATE_WHEN_RAISED": "0",
                    "PORT_CACHE_DIR": str(self.dir / f"cache_{role}"), "PORT_DATA_DIR": str(side), "PORT_NO_DIALOG": "1",
                    "PORT_WINDOW_MINIMIZED": self.args.window_env})
        if not self.args.paced:
            env["PORT_TURBO"] = "1"
        else:
            env.pop("PORT_TURBO", None)
        env.pop("PORT_UPNP_IGD_URL", None)  # no router unless the case starts the mock (the hooks never search the network either)
        env.update(env_extra or {})
        cmd = [self.args.exe, "--vs-auto", str(auto), "--windowed", "--mute", "--card-dir", str(self.dir / f"card_{role}"),
               "--settings", str(self.dir / f"{role}.ini"), "--disc", self.args.disc,
               "--mods-dir", str(self.dir / f"mods_{role}")] + (["--window", self.args.window] if self.args.window else []) + (extra or [])
        (self.dir / f"mods_{role}").mkdir(parents=True, exist_ok=True)
        log = self.dir / f"{role}.log"
        self.logs[role] = log
        f = open(log, "w", encoding="utf-8", errors="replace")
        self.procs[role] = guard(subprocess.Popen(cmd, stdout=f, stderr=subprocess.STDOUT, cwd=str(self.dir), env=env))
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


def start_pair(run: Run, host: dict, guest: dict) -> bool:
    run.start("host", run.auto("host", host))
    if not run.wait_line("host", r"\[vso\] hosting on port", 120):
        run.wait_all(5)
        return False
    run.start("guest", run.auto("guest", guest))
    return True


def closed_line(text: str) -> str:
    m = re.findall(r"\[vso\] closed: ([^\n]*)", text)
    return m[-1] if m else ""


def case_claim(args, port) -> bool:
    """The guest's program goes on but sends nothing (stall_live: like a minimised window) for 20 s at tick 300 of round 1; the host's
    stall timeout is 3 s and it presses Claim the win with the mouse. Both end: the host with its win, the guest with the claim."""
    run = Run(args, "claim", port)
    vs = write(run.dir / "rules.vs", session_text("format = best_of 3\narena = 3\nstalemate_cap = 30\n", TEAM_H, TEAM_G))
    if not start_pair(run, {"session": vs, "computer": "1", "stall_timeout": "3000", "not_responding": "claim", "press_via": "mouse"},
                      {"session": vs, "computer": "1", "stall_timeout": "3000", "stall_tick": "300", "stall_ms": "20000",
                       "stall_live": "1", "expect_closed": "1"}):
        return report(run, False, ["the host did not start hosting"])
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    win = re.search(r"\[vso\] ([^\n]*was not responding: you win the series[^\n]*)", th)
    pressed = re.search(r"\[menu\] stall buttons: test press of Claim the win by the mouse", th) is not None
    ok = (codes == {"host": 0, "guest": 0} and win is not None and pressed and "player 2 forfeits" in th and
          "claimed the win: this game stopped responding" in closed_line(tg))
    return report(run, ok, [f"exit codes {codes}", f"host: {win.group(1) if win else 'no claim line'}", f"host pressed by the mouse: {pressed}",
                            f"host: {series_line(th)}", f"guest: {closed_line(tg) or 'no closed line'}"])


def case_keep_waiting(args, port) -> bool:
    """The guest sends nothing for 11 s at tick 300 of a single round; the host's stall timeout is 3 s and it presses Keep waiting
    twice, by the gamepad and then by the keyboard. The round goes on and ends with the same result and hash on both."""
    run = Run(args, "keep_waiting", port)
    vs = write(run.dir / "rules.vs", session_text("format = single\narena = 5\nstalemate_cap = 3\n", TEAM_H, TEAM_G))
    if not start_pair(run, {"session": vs, "computer": "1", "stall_timeout": "3000", "not_responding": "wait", "press_via": "pad,key"},
                      {"session": vs, "computer": "1", "stall_tick": "300", "stall_ms": "11000", "stall_live": "1"}):
        return report(run, False, ["the host did not start hosting"])
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    rh, rg = results(th), results(tg)
    waits = re.findall(r"\[vso\] Keep waiting: [^\n]*", th)
    by = re.findall(r"\[menu\] stall buttons: test press of Keep waiting by the (\w+)", th)
    ok = codes == {"host": 0, "guest": 0} and rh and rh == rg and len(waits) == 2 and by == ["gamepad", "keyboard"]
    return report(run, ok, [f"exit codes {codes}", f"Keep waiting pressed {len(waits)} times, by {by}"] + waits +
                  [f"results equal: {rh == rg} {rh}", f"host: {hash_checks(th)}", f"guest: {hash_checks(tg)}"])


def case_claim_between(args, port) -> bool:
    """Between rounds (the lockstep at the root, the picks): the guest sends nothing for 20 s; the host claims with the keyboard."""
    run = Run(args, "claim_between", port)
    vs = write(run.dir / "rules.vs", session_text("format = best_of 3\narena = 5\nstalemate_cap = 3\n", TEAM_H, TEAM_G))
    if not start_pair(run, {"session": vs, "computer": "1", "stall_timeout": "3000", "not_responding": "claim", "press_via": "key"},
                      {"session": vs, "computer": "1", "stall_timeout": "3000", "stall_tick": "pick", "stall_ms": "20000",
                       "stall_live": "1", "expect_closed": "1"}):
        return report(run, False, ["the host did not start hosting"])
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    win = re.search(r"\[vso\] ([^\n]*was not responding: you win the series[^\n]*)", th)
    pressed = re.search(r"\[menu\] stall buttons: test press of Claim the win by the keyboard", th) is not None
    in_pick = re.search(r"\[vso\] pick -> end", th) is not None or re.search(r"\[vso\] starting -> end", th) is not None
    ok = (codes == {"host": 0, "guest": 0} and win is not None and pressed and in_pick and
          "claimed the win: this game stopped responding" in closed_line(tg))
    return report(run, ok, [f"exit codes {codes}", f"host: {win.group(1) if win else 'no claim line'}", f"between rounds: {in_pick}",
                            f"host pressed by the keyboard: {pressed}", f"host: {series_line(th)}",
                            f"guest: {closed_line(tg) or 'no closed line'}"])


def case_freeze(args, port) -> bool:
    """The guest's whole program stops for 7 s (no events, no network) with a grace timer of 3 s: the host wins by the lost connection,
    and the guest, back, says that this game stopped responding (not a win for both)."""
    run = Run(args, "freeze", port)
    vs = write(run.dir / "rules.vs", session_text("format = best_of 3\narena = 3\nstalemate_cap = 30\n", TEAM_H, TEAM_G))
    if not start_pair(run, {"session": vs, "computer": "1", "timeout": "3000"},
                      {"session": vs, "computer": "1", "timeout": "3000", "stall_tick": "300", "stall_ms": "7000",
                       "expect_closed": "1"}):
        return report(run, False, ["the host did not start hosting"])
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    win = re.search(r"\[vso\] ([^\n]*lost the connection: you win the series[^\n]*)", th)
    ok = codes == {"host": 0, "guest": 0} and win is not None and "This game stopped responding" in closed_line(tg)
    return report(run, ok, [f"exit codes {codes}", f"host: {win.group(1) if win else 'no forfeit line'}",
                            f"guest: {closed_line(tg) or 'no closed line'}"])


TEAM_GC = "2@30; 4@30+20, 5@30+20, 6@30+20"  # every guest monster carries Sparks (card 20: one enemy), so its card list (X) opens


def gone_trail(text: str) -> list[str]:
    """The phases of the side handed to the computer, from the versus core's menu-back hook (OV4X)."""
    return re.findall(r"\[versus\] round \d+: side \d \(handed to the computer\) in phase ([0-9A-F]{2})", text)


def after_lockstep(text: str) -> list[str]:
    """The battle phases this side saw once the lockstep had ended (the test hooks' trail)."""
    return [m[1] for m in re.findall(r"\[vso\] test hooks: phase ([0-9A-F]{2}) -> ([0-9A-F]{2}), acting [0-9A-F]+ \(([^)]*)\)", text)
            if "after the lockstep" in m[2]]


def wording(text: str) -> str:
    m = re.findall(r"\[versus\] forfeit wording: ([^\n]*)", text)
    return m[-1] if m else ""


def forfeit_submenu_run(args, port: int, name: str, presses: str, phase: str, how: str) -> bool:
    """The guest's side is human, played by scripted presses (presses); it opens a sub-menu and its player goes while it is open
    (stall_tick = 1:PHASE): `claim` (the guest sends nothing, the host claims), `freeze` (the guest's program stops for 7 s: the
    host's grace runs out) or `kill` (the guest's process is stopped). The host's battle must back that side out of the sub-menu by
    the menu-back hook (B frames towards the command menu; the forfeit's force-end then ends the battle in phase 4 or 5, before the
    computer would take the turn) and end by itself, with the reason's wording on the end screen."""
    run = Run(args, f"forfeit_submenu_{name}", port)
    vs = write(run.dir / "rules.vs", session_text("format = best_of 3\narena = 3\nstalemate_cap = 30\n", TEAM_H, TEAM_GC))
    host = {"session": vs, "computer": "1", "timeout": "3000"}
    guest = {"session": vs, "computer": "0", "timeout": "3000", "presses": presses, "stall_tick": f"1:{phase}"}
    if how == "claim":
        host.update({"stall_timeout": "3000", "not_responding": "claim", "press_via": "key"})
        guest.update({"stall_timeout": "3000", "stall_ms": "20000", "stall_live": "1", "expect_closed": "1"})
    elif how == "freeze":
        guest.update({"stall_ms": "7000", "expect_closed": "1"})
    else:
        guest.update({"stall_ms": "120000"})  # stopped by this script during its stall
    if not start_pair(run, host, guest):
        return report(run, False, ["the host did not start hosting"])
    killed = ""
    if how == "kill":
        if run.wait_line("guest", r"\[vso\] test hooks: this side stops for", args.timeout):
            run.kill("guest")
            killed = "the guest's process was stopped in the sub-menu"
        else:
            killed = "the guest never reached the sub-menu"
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    trail = gone_trail(th)
    reason = {"claim": "was not responding", "freeze": "lost the connection", "kill": "lost the connection"}[how]
    pressed = re.findall(r"\[vso\] test hooks: side 1 presses ([0-9A-F]+) in phase ([0-9A-F]{2})", tg)
    reached = re.search(rf"\[vso\] test hooks: side 1 has been in phase {phase.upper():0>2} for", tg) is not None
    backs = re.search(r"round \d+ ended after player 2 left \(([^)]*)\)", th)
    want_codes = {"host": 0} if how == "kill" else {"host": 0, "guest": 0}
    got_codes = {"host": codes.get("host")} if how == "kill" else codes
    path = after_lockstep(th)
    end_at = next((i for i, p in enumerate(path) if p in ("7F", "80")), -1)
    menu = {"04", "05", "08", "0D", "13", "14", "15", "16", "7D", "7E"}
    ok = (got_codes == want_codes and reached and "player 2 forfeits" in th and trail and trail[0] == phase.upper().zfill(2)
          and all(p in menu for p in trail) and end_at > 0 and path[end_at - 1] in ("04", "05") and all(p in menu for p in path[:end_at])
          and f"Bob {reason}" in wording(th) and backs is not None and "battle -> end" in th)
    notes = [f"exit codes {codes}" + (f" ({killed})" if killed else ""),
             f"guest presses (button, phase): {pressed}; reached phase {phase}: {reached}",
             f"host: the gone side's phases (menu-back hook): {' -> '.join(trail)}",
             f"host: phases after the lockstep: {' -> '.join(path[:12])}",
             f"host: {backs.group(0) if backs else 'no round end line'}",
             f"host: {wording(th) or 'no wording line'}", f"host: {series_line(th)}"]
    if how != "kill":
        notes.append(f"guest: {closed_line(tg) or 'no closed line'}")
    return report(run, bool(ok), notes)


def case_forfeit_submenu(args, port) -> bool:
    """A human side in a command sub-menu when its player goes: the card list (phase 8) and a claim, the information window's
    detail page (0x7E) and a frozen program, the target choice (0x16) and a stopped process."""
    ok = forfeit_submenu_run(args, port, "cards", "5:X", "8", "claim")
    ok = forfeit_submenu_run(args, port + 100, "info", "5:Y,7D:A", "7E", "freeze") and ok
    ok = forfeit_submenu_run(args, port + 200, "target", "5:A", "16", "kill") and ok
    return ok


def case_guest_pad(args, port) -> bool:
    """The host goes (its program stops for 7 s; the guest's grace is 3 s) while the guest's human side is choosing its target
    (phase 0x16, stall_tick = 1:16 on the host). Afterwards the guest's own pad (port 0, OV4W's port_vs_set_local_side) must drive its
    side: it confirms the attack (A) after the lockstep has ended, the attack runs (0x17 on), and the battle ends by itself with the
    guest's win. (In the command menu itself the forfeit's force-end ends the battle on the next tick, before any press.)"""
    run = Run(args, "guest_pad", port)
    vs = write(run.dir / "rules.vs", session_text("format = best_of 3\narena = 3\nstalemate_cap = 30\n", TEAM_H, TEAM_GC))
    if not start_pair(run, {"session": vs, "computer": "1", "timeout": "3000", "stall_tick": "1:16", "stall_ms": "7000",
                            "expect_closed": "1"},
                      {"session": vs, "computer": "0", "timeout": "3000", "presses": "5:A,!16:A"}):
        return report(run, False, ["the host did not start hosting"])
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    presses = re.findall(r"\[vso\] test hooks: side 1 presses ([0-9A-F]+) in phase ([0-9A-F]{2}) \(([^)]*)\)", tg)
    after = [p for p in presses if "its own pad after the lockstep" in p[2]]
    path = after_lockstep(tg)
    win = re.search(r"\[vso\] ([^\n]*lost the connection: you win the series[^\n]*)", tg)
    ok = (codes == {"host": 0, "guest": 0} and len(presses) == 2 and len(after) == 1 and after[0][1] == "16" and win is not None and
          "player 1 forfeits" in tg and "17" in path and any(p in path for p in ("7F", "80")) and
          "Alice lost the connection" in wording(tg) and "battle -> end" in tg)
    return report(run, bool(ok), [f"exit codes {codes}", f"guest presses: {presses}",
                                  f"guest's phases after the lockstep: {' -> '.join(path[:30])}",
                                  f"guest: {win.group(1) if win else 'no forfeit line'}", f"guest: {wording(tg) or 'no wording line'}",
                                  f"guest: {series_line(tg)}", f"host: {closed_line(th) or 'no closed line'}"])


def case_leave_battle(args, port) -> bool:
    """The guest presses Leave during round 1's battle (leave = battle): the host's side wins with the Leave's own wording
    (the end screen's heading and the backdrop both "Alice wins: Bob left"), the other reasons' wording is not used."""
    run = Run(args, "leave_battle", port)
    vs = write(run.dir / "rules.vs", session_text("format = best_of 3\narena = 3\nstalemate_cap = 30\n", TEAM_H, TEAM_G))
    if not start_pair(run, {"session": vs, "computer": "1"}, {"session": vs, "computer": "1", "leave": "battle"}):
        return report(run, False, ["the host did not start hosting"])
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    win = re.search(r"\[vso\] ([^\n]*left: you win the series[^\n]*)", th)
    ok = (codes == {"host": 0, "guest": 0} and win is not None and "Leave during the battle" in tg and "player 2 forfeits" in th and
          wording(th) == 'heading "Alice wins: Bob left", backdrop "Alice wins: Bob left"' and "battle -> end" in th)
    return report(run, bool(ok), [f"exit codes {codes}", f"host: {win.group(1) if win else 'no forfeit line'}",
                                  f"host: {wording(th) or 'no wording line'}", f"host: {series_line(th)}"])


def start_mock(run: Run, name: str, extra: list[str]):
    log = run.dir / f"{name}.log"
    f = open(log, "w", encoding="utf-8")
    mock = Path(__file__).resolve().parent / "upnp_mock.py"
    p = guard(subprocess.Popen([sys.executable, "-u", str(mock), "--port", "0"] + extra, stdout=f, stderr=subprocess.STDOUT))
    end = time.time() + 20
    while time.time() < end:
        m = re.search(r"PORT_UPNP_IGD_URL=(\S+)", log.read_text(encoding="utf-8", errors="replace"))
        if m:
            return p, m.group(1), log
        time.sleep(0.2)
    p.kill()
    return None, "", log


def case_upnp(args, port) -> bool:
    """Try UPnP ticked, against the mock router on 127.0.0.1 (never a real router: PORT_UPNP_IGD_URL, discovery forbidden): mapped
    (the hosting screen gives the router's address first; the forwarding removed at Cancel), then the port taken by another device."""
    run = Run(args, "upnp", port)
    vs = write(run.dir / "rules.vs", session_text("", TEAM_H, TEAM_G))
    notes, ok = [], True
    for sub, extra, want in (("mapped", ["--desc-delay-ms", "1500"], "mapped"),
                             ("taken", ["--taken-by", "192.168.1.50", "--game-port", str(port)], "failed")):
        mock, url, mlog = start_mock(run, f"mock_{sub}", extra)
        if mock is None:
            return report(run, False, ["the mock router did not start"])
        lines = {"session": vs, "computer": "1", "upnp": "1", "leave_hosting": "1"}
        if args.shots:
            lines["shots"] = str(Path(args.shots) / "upnp" / sub)
            Path(lines["shots"]).mkdir(parents=True, exist_ok=True)
        run.start("host", run.auto("host", lines),
                  env_extra={"PORT_UPNP_IGD_URL": url})
        codes = run.wait_all(240)
        time.sleep(0.5)
        mock.kill()
        mock.wait(10)
        th, ml = run.text("host"), mlog.read_text(encoding="utf-8", errors="replace")
        (run.dir / f"host_{sub}.log").write_text(th, encoding="utf-8")
        said = re.search(r"\[vso\] test hooks: the hosting screen says: ([^\n]*)", th)
        if want == "mapped":
            good = (codes.get("host") == 0 and "UPnP: mapped" in th and said is not None and said.group(1).startswith(f"203.0.113.7:{port}")
                    and f"mapped UDP {port}" in ml and f"removed UDP {port}" in ml and "forwarding is removed" in th)
        else:
            good = (codes.get("host") == 0 and "UPnP: failed (fail 2" in th and said is not None and "192.168.1.50" in said.group(1)
                    and "mapped UDP" not in ml)
        ok = ok and good
        notes += [f"{sub}: {'ok' if good else 'WRONG'}, exit {codes.get('host')}", f"  screen: {said.group(1) if said else 'nothing'}",
                  f"  router: {'; '.join(l.strip() for l in ml.splitlines() if 'mapped' in l or 'removed' in l or 'error' in l)}"]
    return report(run, ok, notes)


def case_menu_focus(args, port) -> bool:
    """A lobby screen opens the Versus tab by itself, and the tab puts the keyboard and gamepad navigation on its main button.
    Part 1, the end screen: on the first end screen the host presses Enter and the guest A without moving the navigation; both
    presses land on Rematch, and the rematch's series is played and compared (not out of step). Part 2, the closed screen: the host
    leaves at the picks; on the guest's closed screen A lands on Back to Host / Join (the closed screen's first Back), which goes
    back to the Host / Join panel."""
    notes = []
    run = Run(args, "menu_focus", port)
    vs = write(run.dir / "rules.vs", session_text("format = single\narena = 5\nstalemate_cap = 3\n", TEAM_H, TEAM_G))
    if not start_pair(run, {"session": vs, "computer": "1", "end_press": "key", "expect_closed": "1"},
                      {"session": vs, "computer": "1", "end_press": "pad", "expect_closed": "1"}):
        return report(run, False, ["the host did not start hosting"])
    codes = run.wait_all(args.timeout)
    ok = codes == {"host": 0, "guest": 0}
    notes.append(f"end screen: exit codes {codes}")
    for role, how in (("host", "Enter by the keyboard"), ("guest", "A by the gamepad")):
        t = run.text(role)
        focus = re.findall(r"\[menu\] the Versus tab opened by itself: the navigation is on ([^\n]*)", t)
        # the press comes after the focus line, and the rematch it asks follows it (no other press in between)
        end = re.search(r"navigation is on Rematch\n(?:(?!\[vso\] rematch asked)[^\n]*\n)*?\[menu\] versus: test press of " +
                        re.escape(how) + r"\n(?:(?!test press)[^\n]*\n)*?\[vso\] rematch asked", t)
        series = re.findall(r"\[versus\] series over: [^\n]*", t)
        compared = re.findall(r"\[vso\] round 1: both games have the same result", t)
        # the rematch's round 1 must compare with the other side's round 1 of the new series, not the last one (out of step)
        good = end is not None and len(series) == 2 and "out of step" not in t and len(compared) >= 1
        ok = ok and good
        notes.append(f"{role}: {'ok' if good else 'FAIL'}: {how} asked the rematch: {end is not None}; {len(series)} series, "
                     f"{len(compared)} result compare(s); the navigation on (in order): {focus}")

    run2 = Run(args, "menu_focus_closed", port)
    if not start_pair(run2, {"session": vs, "computer": "1", "leave": "pick", "expect_closed": "1"},
                      {"session": vs, "computer": "1", "closed_press": "pad", "expect_closed": "1"}):
        return report(run, False, notes + ["closed screen: the host did not start hosting"])
    codes = run2.wait_all(240)
    tg = run2.text("guest")
    closed = re.search(r"navigation is on Back to Host / Join\n(?:(?!test press)[^\n]*\n)*?\[menu\] versus: test press of A by the "
                       r"gamepad\n(?:[^\n]*\n)*?\[vso\] closed -> start\n"
                       # the Host / Join panel's own button takes the navigation (not the pressed one of the screen before)
                       r"(?:(?!navigation is on)[^\n]*\n)*?[^\n]*navigation is on (?:Start hosting|Connect)\n", tg)
    good = codes == {"host": 0, "guest": 0} and closed is not None and "press did nothing" not in tg
    ok = ok and good
    notes.append(f"closed screen: {'ok' if good else 'FAIL'}: exit codes {codes}; the guest's A pressed Back to Host / Join: "
                 f"{closed is not None}")
    return report(run, bool(ok), notes)


def case_view(args, port) -> bool:
    """OV6, the view: a best of 3 with the win screen after every round on both PCs and the guest's turned arena on (versus.mirror =
    on in the guest's settings). The guest's side is human for round 1, played by presses that step the camera and the target with
    left and right (swapped by the guest's view before they are sent), so the swapped pad travels in the lockstep. The rounds' results
    and every state hash must stay equal; each PC must show the win screen for every round; the guest must have drawn turned."""
    run = Run(args, "view", port)
    vs = write(run.dir / "rules.vs", session_text("format = best_of 3\nlevels = cap 40\ncards = 2\narena = 3, 5\nstalemate_cap = 4\n"
                                                  "turn_time = 3\n", TEAM_H, TEAM_GC))
    write(run.dir / "guest.ini", "versus.mirror = on\n")
    env = {"PORT_VS_VIEW_SHOTS": str(Path(args.shots) / "view")} if args.shots else {}
    if args.shots:
        Path(env["PORT_VS_VIEW_SHOTS"]).mkdir(parents=True, exist_ok=True)
    run.start("host", run.auto("host", {"session": vs, "computer": "1"}), env_extra=env)
    if not run.wait_line("host", r"\[vso\] hosting on port", 120):
        run.wait_all(5)
        return report(run, False, ["the host did not start hosting"])
    run.start("guest", run.auto("guest", {"session": vs, "computer": "0", "presses": "5:LEFT,5:LEFT,5:RIGHT,5:A,16:RIGHT,16:LEFT,16:A"}),
              env_extra=env)
    codes = run.wait_all(args.timeout)
    th, tg = run.text("host"), run.text("guest")
    rh, rg = results(th), results(tg)
    wins_h = re.findall(r"\[vsview\] win screen for round (\d+) \(", th)
    wins_g = re.findall(r"\[vsview\] win screen for round (\d+) \(", tg)
    turned = re.findall(r"\[vsview\] arena (\d+): the guest's view is turned \(versus\.mirror\)", tg)
    swaps = re.findall(r"left and right swapped on (\d+) ticks", tg)
    # FLASH144: the screen-space prims (a monster's entry draws the arena back from a copy with them) are drawn unturned
    screen = re.findall(r"(\d+) screen-space left as they are", tg)
    host_turned = "the guest's view is turned" in th
    presses = re.findall(r"\[vso\] test hooks: side 1 presses ([0-9A-F]+) in phase ([0-9A-F]{2})", tg)
    played = len(rh)
    ok = (codes == {"host": 0, "guest": 0} and rh and rh == rg and series_line(th) == series_line(tg) != "" and
          sorted(set(wins_h)) == sorted(set(wins_g)) == [str(i) for i in range(1, played + 1)] and len(turned) == played and
          not host_turned and len(presses) >= 4 and swaps and int(swaps[0]) > 0 and screen and all(int(n) > 0 for n in screen))
    notes = [f"exit codes {codes}", f"rounds compared: host {len(rh)}, guest {len(rg)}"]
    notes += [f"round {r[0]}: {r[1]}, hash {r[2]}" for r in rh]
    notes += [f"win screens: host rounds {wins_h}, guest rounds {wins_g}", f"guest turned in arenas {turned}; host turned: {host_turned}",
              f"guest presses (button, phase): {presses}", f"guest: left/right swapped on {swaps} ticks (per battle)",
              f"guest: screen-space matrix loads left unturned per battle: {screen}",
              f"series (host): {series_line(th)}", f"host: {hash_checks(th)}", f"guest: {hash_checks(tg)}"]
    return report(run, bool(ok), notes)


CAM_SEEDS = "1A2B3C4D,5E6F7081,92A3B4C5"


def case_free_camera(args, port) -> bool:
    """VSCAM, the free camera: a best of 3 (both sides computers, the guest's arena turned) in which each side holds Z and moves the
    C-stick and the triggers through every battle (PORT_VS_CAM_TEST=sweep: on its own pad before it is sent, so what goes out is
    what the camera leaves of it), then the same series again with the same seeds and nobody touching the camera. Both runs must
    agree on both PCs (results, state hashes, every hash check), the camera run's views must have moved on both PCs in every
    battle, and the two runs must give the same round results and state hashes: the free camera changes nothing the game sees."""
    seeds = args.seeds or CAM_SEEDS
    runs = {}
    notes = []
    ok = True
    for name, cam in (("free_camera", True), ("free_camera_base", False)):
        run = Run(args, name, port + (0 if cam else 1))  # UDP: the next case may use port + 1 after this one
        vs = write(run.dir / "rules.vs", session_text(RULES_BO3, TEAM_H, TEAM_G))
        env = {"PORT_VS_CAM_TEST": "sweep"} if cam else {}
        if cam and args.shots:
            env["PORT_VS_VIEW_SHOTS"] = str(Path(args.shots) / "free_camera")
            Path(env["PORT_VS_VIEW_SHOTS"]).mkdir(parents=True, exist_ok=True)
        run.start("host", run.auto("host", {"session": vs, "computer": "1", "seeds": seeds}), env_extra=env)
        if not run.wait_line("host", r"\[vso\] hosting on port", 120):
            run.wait_all(5)
            return report(run, False, ["the host did not start hosting"])
        run.start("guest", run.auto("guest", {"session": vs, "computer": "1", "seeds": seeds}), env_extra=env)
        codes = run.wait_all(args.timeout)
        th, tg = run.text("host"), run.text("guest")
        rh, rg = results(th), results(tg)
        good = codes == {"host": 0, "guest": 0} and bool(rh) and rh == rg and series_line(th) == series_line(tg) != ""
        mh = [int(n) for n in re.findall(r"\[vscam\] battle over: the view moved on (\d+) ticks", th)]
        mg = [int(n) for n in re.findall(r"\[vscam\] battle over: the view moved on (\d+) ticks", tg)]
        masked_h = [int(n) for n in re.findall(r"(\d+) pad reads with the camera input taken off", th)]
        masked_g = [int(n) for n in re.findall(r"(\d+) pad reads with the camera input taken off", tg)]
        rc = re.findall(r"(\d+) resets, (\d+) cuts", th)
        if cam:
            good = good and len(mh) >= len(rh) and len(mg) >= len(rg) and all(n > 0 for n in mh + mg) and all(n > 0 for n in masked_h + masked_g)
        else:
            good = good and not any(n > 0 for n in mh + mg) and not any(n > 0 for n in masked_h + masked_g)
        ok = ok and good
        runs[name] = rh
        notes.append(f"{name}: {'ok' if good else 'FAIL'}: exit codes {codes}, rounds compared: host {len(rh)}, guest {len(rg)}")
        notes += [f"  round {r[0]}: {r[1]}, hash {r[2]}" for r in rh]
        notes += [f"  views moved per battle: host {mh}, guest {mg}; camera input taken off the pad: host {masked_h}, guest {masked_g}",
                  f"  resets / cuts (host): {rc}", f"  series (host): {series_line(th)}",
                  f"  host: {hash_checks(th)}", f"  guest: {hash_checks(tg)}"]
    same = runs.get("free_camera") == runs.get("free_camera_base") and bool(runs.get("free_camera"))
    ok = ok and same
    notes.append(f"the camera run and the untouched run give the same rounds and hashes: {same}")
    return report(Run(args, "free_camera", port), bool(ok), notes)


CASES = {"series": case_series, "mismatch": case_mismatch, "leave_rules": case_leave_rules, "disconnect": case_disconnect,
         "stall": case_stall, "turn_timer": case_turn_timer, "claim": case_claim, "keep_waiting": case_keep_waiting,
         "claim_between": case_claim_between, "freeze": case_freeze, "upnp": case_upnp,
         "forfeit_submenu": case_forfeit_submenu, "guest_pad": case_guest_pad, "leave_battle": case_leave_battle,
         "menu_focus": case_menu_focus, "view": case_view, "free_camera": case_free_camera}
# OV5's replay cases (tools/checks/vs_replay_test.py)
import vs_replay_test  # noqa: E402
for _name in ("replay", "replay_tamper", "replay_rotate", "desync"):
    CASES[_name] = (lambda f: lambda args, port: f(sys.modules[__name__], args, port))(getattr(vs_replay_test, "case_" + _name))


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
    ap.add_argument("--pos", default="", help="window positions HOST,GUEST as X1,Y1,X2,Y2 (default 2080,100,2500,300; monitor 2)")
    ap.add_argument("--window", default="", help="both windows' size WxH (the program's --window), e.g. 1920x1080 for a widescreen check")
    ap.add_argument("--seeds", default="", help="hex seeds of stages 1, 2, ... from a logged run ('[vso] stage N: the seed is X')")
    ap.add_argument("--window-mode", default="", choices=["", "minimized", "offscreen", "normal"],
                    help="the windows at start (PORT_WINDOW_MINIMIZED): minimized, or beyond the desktop with --shots (the default)")
    ap.add_argument("cases", nargs="+")
    args = ap.parse_args()
    # docs/testing.md "Minimized test windows": a minimized window cannot be screenshotted (the compositor keeps no picture of it)
    mode = args.window_mode or ("offscreen" if args.shots else "minimized")
    args.window_env = {"minimized": "1", "offscreen": "offscreen", "normal": "0"}[mode]
    if args.pos:
        v = [s.strip() for s in args.pos.split(",")]
        if len(v) != 4 or not all(s.lstrip("-").isdigit() for s in v):
            ap.error("--pos takes X1,Y1,X2,Y2 (the host's window, then the guest's)")
        POS["host"], POS["guest"] = f"{v[0]},{v[1]}", f"{v[2]},{v[3]}"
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
