#!/usr/bin/env python3
"""In-game proof of the data mods (docs/mods.md, "Stage 2"): plays the title into challenge mode with the pad (through --autoplay) and
takes screenshots of the screens that show a monster's name and stats, with and without a data mod.

    python tools/checks/moddata_flows.py challenge --mods <mods dir> --out <shot dir> [--exe EXE] [--card DIR] [--ini FILE]

The mods folder must hold the mods under test (make_test_mod.py datamod); pass an empty folder for the baseline. Everything runs
windowed and muted on the second monitor (PORT_WINDOW_POS) with its own memory card folder and settings file. Nothing here touches
the real keyboard or mouse: the pad status is injected inside the game process.
"""
import argparse
import os
import shutil
import sys

_here = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [_here, os.path.dirname(_here)]  # tools/checks and tools/ (autoplay, story_*)

from autoplay import start  # noqa: E402

failures = 0


def check(ok, what):
    global failures
    print('[check] %s: %s' % ('PASS' if ok else 'FAIL', what))
    if not ok:
        failures += 1


def title_state(s):
    return tuple(s.ints('title')) if s.get('title') else (-1,) * 5


def card(s):
    v = s.ints('cardmenu')
    return tuple(v) if v else (-1,) * 11


def to_challenge_grid(g, shots, tag):
    """Title -> NEW GAME -> CHALLENGE -> level -> hero -> Marshal Select -> a marshal's formation -> the first slot's monster grid."""
    g.wait_until(lambda s: s.f >= 400, what='the title screen')
    g.press('START', after=40)
    g.wait_until(lambda s: title_state(s)[0] == 4, what='NEW GAME / LOAD GAME', max_frames=600)
    g.wait(40)
    g.press('A', after=60)                                   # NEW GAME
    g.wait_until(lambda s: title_state(s)[0] == 5, what='STORY / CHALLENGE', max_frames=600)
    g.wait(40)
    g.press('DOWN', after=20)
    g.press('A', after=60)                                   # CHALLENGE
    g.wait_until(lambda s: title_state(s)[0] == 13, what='the level list', max_frames=3000)
    g.wait(40)
    g.press('DOWN', after=20)
    g.press('A', after=60)                                   # the second level
    g.wait_until(lambda s: title_state(s)[0] == 14, what='the hero select', max_frames=3000)
    g.wait(40)
    g.press('A', after=30)                                   # the first hero
    s = g.wait_until(lambda s: s.scene in (1, 2) and card(s)[0] == 0, what='the Marshal Select', max_frames=3000)
    g.wait(60)
    g.shot(os.path.join(shots, tag + '_01_marshal_select.png').replace('\\', '/'))
    g.wait(4)
    g.press('A', after=60)                                   # a marshal: his formation
    g.wait_until(lambda s: card(s)[0] == 3, what='the formation', max_frames=600)
    g.wait(40)
    g.shot(os.path.join(shots, tag + '_02_formation.png').replace('\\', '/'))
    g.wait(4)
    g.press('A', after=60)                                   # the first slot: the monster grid
    s = g.wait_until(lambda s: card(s)[0] == 4, what='the monster grid', max_frames=600)
    g.wait(60)
    g.shot(os.path.join(shots, tag + '_03_grid.png').replace('\\', '/'))
    g.wait(4)
    return s


def flow_challenge(a):
    os.makedirs(a.out, exist_ok=True)
    card_dir = a.card + '_' + a.tag
    shutil.rmtree(card_dir, ignore_errors=True)
    os.makedirs(card_dir, exist_ok=True)
    if os.path.exists(a.ini):
        os.remove(a.ini)
    args = ['--windowed', '--settings', a.ini, '--mods-dir', a.mods] + a.extra
    g = start(args, log_path=os.path.join(a.out, a.tag + '.log'), env_extra={'PORT_WINDOW_POS': '2900,500'}, card=card_dir, exe=a.exe)
    try:
        s = to_challenge_grid(g, a.out, a.tag)
        check(card(s)[0] == 4, 'the monster grid of the challenge is open (state %s)' % (card(s),))
        # the first grid cell is monster 0: INFO (Y) shows its name, level and stats (the base values of the table at the start of the challenge)
        g.press('Y', after=90)
        g.shot(os.path.join(a.out, a.tag + '_03b_info.png').replace('\\', '/'))
        g.wait(4)
        g.press('B', after=60)
        g.press('RIGHT', after=30)
        g.shot(os.path.join(a.out, a.tag + '_04_grid_right.png').replace('\\', '/'))
        g.wait(4)
        g.press('RIGHT', after=30)
        g.shot(os.path.join(a.out, a.tag + '_05_grid_right2.png').replace('\\', '/'))
        g.wait(4)
    finally:
        if not g.finished:
            g.quit()
    log = open(os.path.join(a.out, a.tag + '.log'), encoding='utf-8', errors='replace').read()
    check('CRASH' not in log and 'ABORT' not in log, 'no crash in the log')
    return failures


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('flow', choices=['challenge'])
    ap.add_argument('--mods', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--tag', default='run')
    ap.add_argument('--exe', default=os.environ.get('YUGIOH_EXE', '<home>/AppData/Local/Temp/ps/fbkmods/yugioh_fk.exe'))
    ap.add_argument('--card', default='<home>/AppData/Local/Temp/ps/fbkmods_run/card_flow')
    ap.add_argument('--ini', default='<home>/AppData/Local/Temp/ps/fbkmods_run/flow.ini')
    ap.add_argument('extra', nargs='*', help='extra game arguments (after --)')
    a = ap.parse_args()
    flow_challenge(a)
    print('[done] %d failure(s)' % failures)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
