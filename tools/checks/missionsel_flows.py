#!/usr/bin/env python3
"""Flows for the mission select and the story unlocks (docs/mission-select.md), played with --autoplay.

    python tools/checks/missionsel_flows.py heroes  --out <dir>   NEW GAME with "offer all three heroes": Joey is listed and starts story 2
    python tools/checks/missionsel_flows.py nooffer --out <dir>   the same without the switch: two heroes, RIGHT twice wraps back to Yugi
    python tools/checks/missionsel_flows.py menu    --out <dir>   the Cheats tab's Story section: start s05 from the title with the menu's op
    python tools/checks/missionsel_flows.py hub     --out <dir>   a jump from the world map menu of a running game (y01 -> j03)

Each flow is one process, unpaced and muted, windowed at PORT_WINDOW_POS (2900,500 by default here), with its own card and settings
under --out. Paths: YUGIOH_EXE, YUGIOH_DISC (autoplay.py). Exit code 0 when every check passed.
"""
import argparse
import os
import shutil
import sys

_here = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [_here, os.path.dirname(_here)]  # tools/checks and tools/ (autoplay, story_*)
import autoplay  # noqa: E402

failures = 0


def check(ok, what):
    global failures
    print('%s: %s' % ('PASS' if ok else 'FAIL', what), flush=True)
    if not ok:
        failures += 1


def title_state(s):
    return [int(x) for x in s.get('title', '0,0,0,0,0').split(',')]


def start(out, name, extra=()):
    card = os.path.join(out, name, 'card')
    shutil.rmtree(card, ignore_errors=True)
    os.makedirs(card, exist_ok=True)
    env = {'PORT_SETTINGS': os.path.join(out, name, 'settings', 'yugioh_fk.ini'), 'PORT_CRASH_DIR': os.path.join(out, name, 'crash')}
    os.makedirs(os.path.dirname(env['PORT_SETTINGS']), exist_ok=True)
    return autoplay.start(['--frames', '200000'] + list(extra), log_path=os.path.join(out, name + '.log'), env_extra=env, card=card)


def to_hero_select(g):
    g.wait_until(lambda s: s.f >= 400, what='the title screen')
    g.press('START', after=76)   # PUSH START
    g.press('A', after=76)       # NEW GAME
    g.press('A', after=136)      # STORY (an empty card: no card question)
    return g.wait_until(lambda s: s.scene == 8 and title_state(s)[0] == 14, max_frames=3000, what='the hero select')


def heroes(out, offer):
    name = 'heroes' if offer else 'nooffer'
    g = start(out, name)
    try:
        if offer:
            g.pending.append('CHEAT on')
            g.pending.append('CHEAT story_offer:1')
        to_hero_select(g)
        g.wait(40)
        g.shot(os.path.join(out, name + '_hero_select.png'))
        g.press('RIGHT', after=20)
        g.press('RIGHT', after=20)
        s = g.state
        sel = title_state(s)[3]
        check(sel == (2 if offer else 0), '%s: RIGHT twice selects %s (sel[2] = %d)' % (name, 'Joey' if offer else 'Yugi again (two heroes)', sel))
        g.shot(os.path.join(out, name + '_hero_picked.png'))
        g.press('A')
        s = g.wait_until(lambda s: s.scene == 5, max_frames=4000, what='the hub')
        check(int(s.get('story', -1)) == (2 if offer else 0), '%s: the hub runs story %s' % (name, s.get('story')))
        check(int(s.get('mission', -1)) == 0, '%s: mission 0' % name)
        s = g.press_until(lambda s: s.scene == 1, 'A', every=30, max_frames=40000, what='Team Make Up')
        check('own=' in s.raw, '%s: Team Make Up reached (%s)' % (name, s.get('own')))
        g.wait(150)                  # the menu fades in
        g.shot(os.path.join(out, name + '_team_menu.png'))
        g.hold('', 3)
    finally:
        if not g.finished:
            g.quit()


def menu(out):
    """The Story section's op from the title (as its button would queue it), then the world map of s05."""
    # the menu is open over the title for the screenshot and closed again before the jump: while it is open the pad goes to the menu
    g = start(out, 'menu', ['--menu-script', '450:open,460:tab=cheats,490:key=Down,495:key=End,500:key=PageDown,505:key=PageDown,520:close',
                            '--shot-dir', out, '--shot', '515'])
    try:
        g.pending.append('CHEAT on')
        g.wait_until(lambda s: s.f >= 600, what='the title screen')
        g.pending.append('CHEAT mission:s05,levels=auto')
        s = g.wait_until(lambda s: s.scene == 5, max_frames=4000, what='the hub after the jump')
        check(int(s.get('story', -1)) == 1 and int(s.get('mission', -1)) == 4, 'menu: the hub runs s05 (story %s mission %s)' % (s.get('story'), s.get('mission')))
        s = g.press_until(lambda s: s.scene == 1, 'A', every=30, max_frames=40000, what='Team Make Up')
        check(s.get('own') is not None, 'menu: Team Make Up of s05 (%s, %s)' % (s.get('own'), s.get('lv')))
        g.wait(150)                  # the menu fades in
        g.shot(os.path.join(out, 'menu_s05_team_menu.png'))
        g.hold('', 3)
    finally:
        if not g.finished:
            g.quit()


def hub(out):
    """A new game of y01 to its world map menu, then a jump from there to j03."""
    g = start(out, 'hub')
    try:
        to_hero_select(g)
        g.press('A')
        g.press_until(lambda s: s.scene == 1, 'A', every=30, max_frames=40000, what='Team Make Up')
        g.hold('', 60)
        g.press_until(lambda s: s.scene == 5 and s.get('hub', '').startswith('0,'), 'B', every=60, max_frames=3000, what='the world map menu')
        g.hold('', 200)
        g.pending.append('CHEAT on')
        g.pending.append('CHEAT mission:j03,levels=keep')
        s = g.wait_until(lambda s: s.scene == 5 and int(s.get('story', -1)) == 2, max_frames=4000, what='the hub of j03')
        check(int(s.get('mission', -1)) == 2, 'hub: jump from the world map menu to j03 (story %s mission %s)' % (s.get('story'), s.get('mission')))
        s = g.press_until(lambda s: s.scene == 1, 'A', every=30, max_frames=40000, what='Team Make Up of j03')
        check(s.get('own') is not None, 'hub: Team Make Up of j03 (%s)' % s.get('own'))
        g.wait(150)                  # the menu fades in
        g.shot(os.path.join(out, 'hub_j03_team_menu.png'))
        g.hold('', 3)
    finally:
        if not g.finished:
            g.quit()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('flow', choices=['heroes', 'nooffer', 'menu', 'hub', 'all'])
    ap.add_argument('--out', required=True)
    args = ap.parse_args()
    os.environ.setdefault('PORT_WINDOW_POS', '2900,500')
    os.makedirs(args.out, exist_ok=True)
    flows = ['heroes', 'nooffer', 'menu', 'hub'] if args.flow == 'all' else [args.flow]
    for f in flows:
        try:
            if f == 'heroes':
                heroes(args.out, True)
            elif f == 'nooffer':
                heroes(args.out, False)
            elif f == 'menu':
                menu(args.out)
            else:
                hub(args.out)
        except Exception as e:  # noqa: BLE001
            check(False, '%s: %s: %s' % (f, type(e).__name__, e))
    print('%d failure(s)' % failures)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
