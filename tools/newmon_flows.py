#!/usr/bin/env python3
"""In-game proof of new monsters (port/docs/mods.md, "Mods, stage 3"): plays the title into challenge mode with the pad (through --autoplay),
finds the mod's new monster in the monster grid, puts it into the first slot of a formation, shows its 3D preview and its info page, and
fights the challenge's first battle with it.

    python port/tools/newmon_flows.py challenge --mods <mods dir> --out <shot dir> [--exe EXE] [--card DIR] [--ini FILE] [--id N]

The mods folder must hold a mod that defines a new monster (make_test_mod.py newmonster). Everything runs windowed and muted on the second
monitor (PORT_WINDOW_POS=2900,500) with its own memory card folder and settings file; the pad status is injected inside the game process.
"""
import argparse
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from autoplay import start  # noqa: E402
from moddata_flows import card, to_challenge_grid  # noqa: E402
from story_play import TARGET_BUTTON  # noqa: E402

failures = 0


def check(ok, what):
    global failures
    print('[check] %s: %s' % ('PASS' if ok else 'FAIL', what))
    if not ok:
        failures += 1


def grid(s):
    v = s.ints('grid')
    return tuple(v) if v else (-1, -1, -1)


def fmon(s):
    v = s.ints('fmon')
    return tuple(v) if v else (-1, -1, -1)


def shot(g, a, name):
    g.shot(os.path.join(a.out, a.tag + '_' + name).replace('\\', '/'))
    g.wait(4)


def to_cell(g, pos):
    """Moves the grid cursor from the first cell to list position `pos`: DOWN for the rows (the grid scrolls), RIGHT for the column."""
    for _ in range(pos // 3):
        g.press('DOWN', after=8)
    for _ in range(pos % 3):
        g.press('RIGHT', after=8)
    return g.wait(20)


def battle(g, max_frames=30000):
    """The challenge battle: A every 40 frames, a target button for the first living enemy when the game asks. Returns the last battle state
    seen and the phases passed through."""
    n = 0
    phases = []
    last = None
    seen = None
    for _ in range(max_frames):
        s = g.state
        if s is None:
            raise RuntimeError('the game ended during the battle')
        if s.scene != 3:
            return seen, phases, s
        seen = s
        pad = ''
        bat = s.ints('bat')
        hp = s.ints('bhp')
        if bat and bat[0] != last:
            phases.append(bat[0])
            last = bat[0]
        if bat and bat[0] in (0x15, 0x16) and len(hp) == 6:
            base = 3 if bat[0] == 0x16 else 0
            alive = [i for i in range(3) if hp[base + i] > 0] or [0]
            if (n % 40) < 4:
                pad = TARGET_BUTTON[alive[0]]
        elif (n % 40) < 4:
            pad = 'A'
        g.step(pad)
        n += 1
    raise TimeoutError('battle: still in the battle after %d frames (phase %s)' % (max_frames, g.state.get('bat')))


def flow_challenge(a):
    os.makedirs(a.out, exist_ok=True)
    card_dir = a.card + '_' + a.tag
    shutil.rmtree(card_dir, ignore_errors=True)
    os.makedirs(card_dir, exist_ok=True)
    if os.path.exists(a.ini):
        os.remove(a.ini)
    args = ['--windowed', '--settings', a.ini, '--mods-dir', a.mods] + a.extra
    log_path = os.path.join(a.out, a.tag + '.log')
    g = start(args, log_path=log_path, env_extra={'PORT_WINDOW_POS': '2900,500'}, card=card_dir, exe=a.exe)
    try:
        s = to_challenge_grid(g, a.out, a.tag)
        n, under, pos = grid(s)
        check(card(s)[0] == 4, 'the monster grid of the challenge is open (state %s)' % (card(s),))
        check(n == 177 + a.count and pos >= 0, 'the grid lists %d monsters (177 retail + %d new); the first new monster is at position %d' % (n, a.count, pos))
        if pos < 0:
            return failures
        s = to_cell(g, pos)
        n, under, _ = grid(s)
        check(under == a.id, 'the cursor is on the new monster (id %d under the cursor, expected %d)' % (under, a.id))
        g.wait(40)
        shot(g, a, '03_grid_newmon.png')
        g.press('A', after=60)                                  # put it into the formation's first slot
        s = g.wait_until(lambda s: card(s)[0] == 3, what='back in the formation', max_frames=600)
        g.wait(90)
        check(a.id in fmon(g.state), 'the formation holds the new monster (fmon %s)' % (fmon(g.state),))
        shot(g, a, '04_formation_preview.png')
        g.press('R', after=40)                                  # the detail window's other pages (traits, specials)
        shot(g, a, '05_detail_page2.png')
        g.press('R', after=40)
        shot(g, a, '05b_detail_page3.png')
        g.press('B', after=60)                                  # back to the marshals
        s = g.wait_until(lambda s: card(s)[0] == 0, what='the marshals', max_frames=600)
        g.wait(40)
        g.press('START', after=10)                              # the challenge's battle
        s = g.wait_until(lambda s: s.scene == 3, what='the battle', max_frames=6000)
        check(s.scene == 3, 'the challenge battle starts (scene %d)' % s.scene)
        g.wait(150)
        shot(g, a, '06_battle_intro.png')
        s = g.state
        bid = s.get('bid', '')
        check(str(a.id) in [x.split(':')[0] for x in bid.split(',')[:3]], 'the battle fields the new monster on the player side (bid %s)' % bid)
        last, phases, after = battle(g)
        check(len(phases) > 3 and any(p in (0x15, 0x16, 5) for p in phases),
              'the battle runs past its intro: %d phase changes, the command and target phases reached (%s)' % (len(phases), ','.join('%X' % p for p in phases[:40])))
        print('[info] last battle state: bid=%s bhp=%s; after the battle scene %d' % (last.get('bid'), last.get('bhp'), after.scene))
        g.wait(120)
        shot(g, a, '07_after_battle.png')
    finally:
        if not g.finished:
            g.quit()
    log = open(log_path, encoding='utf-8', errors='replace').read()
    check('CRASH' not in log and 'ABORT' not in log, 'no crash in the log')
    check('[mods] new monster %d' % a.id in log, 'the log names the new monster (id %d)' % a.id)
    return failures


def flow_grid(a):
    """No mod needed: the same screens as the challenge flow up to the monster grid, the grid scrolled and moved, the formation with the
    monster picked and its detail pages. Run it with two builds (paced: --paced) and compare the folders with compare_shots.py."""
    os.makedirs(a.out, exist_ok=True)
    card_dir = a.card + '_' + a.tag
    shutil.rmtree(card_dir, ignore_errors=True)
    os.makedirs(card_dir, exist_ok=True)
    if os.path.exists(a.ini):
        os.remove(a.ini)
    args = ['--windowed', '--settings', a.ini, '--mods-dir', a.mods] + a.extra
    log_path = os.path.join(a.out, a.tag + '.log')
    env = {'PORT_WINDOW_POS': '2900,500'}
    if a.paced:
        env['PORT_TURBO'] = '0'
    g = start(args, log_path=log_path, env_extra=env, card=card_dir, exe=a.exe)
    try:
        s = to_challenge_grid(g, a.out, a.tag)
        check(card(s)[0] == 4, 'the monster grid of the challenge is open (state %s)' % (card(s),))
        for i in range(7):
            g.press('DOWN', after=8)
        g.press('RIGHT', after=30)
        shot(g, a, '04_grid_moved.png')
        for i in range(30):
            g.press('DOWN', after=6)
        g.wait(30)
        shot(g, a, '05_grid_far.png')
        g.press('A', after=60)
        g.wait_until(lambda s: card(s)[0] == 3, what='back in the formation', max_frames=600)
        g.wait(90)
        shot(g, a, '06_formation.png')
        g.press('R', after=40)
        shot(g, a, '07_detail2.png')
        g.press('R', after=40)
        shot(g, a, '08_detail3.png')
    finally:
        if not g.finished:
            g.quit()
    log = open(log_path, encoding='utf-8', errors='replace').read()
    check('CRASH' not in log and 'ABORT' not in log, 'no crash in the log')
    return failures


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('flow', choices=['challenge', 'grid'])
    ap.add_argument('--paced', action='store_true', help='run paced at 30 Hz (PORT_TURBO=0): repeatable frames for comparisons')
    ap.add_argument('--mods', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--tag', default='newmon')
    ap.add_argument('--id', type=int, default=0xBB, help='the id the new monster gets (the first free one: 187)')
    ap.add_argument('--count', type=int, default=1, help='how many new monsters the mods define')
    ap.add_argument('--exe', default=os.environ.get('YUGIOH_EXE', '<scratch>/fbknew/yugioh_fk.exe'))
    ap.add_argument('--card', default='<scratch>/newmon/card_flow')
    ap.add_argument('--ini', default='<scratch>/newmon/flow.ini')
    ap.add_argument('extra', nargs='*', help='extra game arguments (after --)')
    a = ap.parse_args()
    {'challenge': flow_challenge, 'grid': flow_grid}[a.flow](a)
    print('[done] %d failure(s)' % failures)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
