#!/usr/bin/env python3
"""Flows for new missions of mods (port/docs/new-missions.md), played with --autoplay.

    python port/tools/newmission_flows.py hub   --out <dir> --mods <mods>   the Cheats tab's mission op starts the new mission from the title:
                                                                              its hub part (title, lines), Team Make Up, START, the map's
                                                                              briefing with the mod's conditions (screenshots)
    python port/tools/newmission_flows.py spec  --out <dir> --mods <mods>   --start-mission y23: refused without the mod, accepted with it
    python port/tools/newmission_flows.py clamp --out <dir> --card <card>   LOAD GAME, without mods, of a save made in the new mission
                                                                              (a story_run.py start save): the game continues at the
                                                                              story's last retail mission, and START plays it

The mods folder is one that make_mission_mod.py wrote (Yugi's story with one new mission). Each flow is one process, unpaced and muted,
windowed at PORT_WINDOW_POS (2080,100 by default), with its own card and settings under --out. Paths: YUGIOH_EXE, YUGIOH_DISC
(autoplay.py). Exit code 0 when every check passed.
"""
import argparse
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import autoplay  # noqa: E402
from story_play import popup_active  # noqa: E402

failures = 0


def check(ok, what):
    global failures
    print('%s: %s' % ('PASS' if ok else 'FAIL', what), flush=True)
    if not ok:
        failures += 1


def start(out, name, extra=(), card_from=None):
    card = os.path.join(out, name, 'card')
    shutil.rmtree(card, ignore_errors=True)
    if card_from:
        shutil.copytree(card_from, card)
    else:
        os.makedirs(card, exist_ok=True)
    env = {'PORT_SETTINGS': os.path.join(out, name, 'settings', 'yugioh_fk.ini'), 'PORT_CRASH_DIR': os.path.join(out, name, 'crash')}
    os.makedirs(os.path.dirname(env['PORT_SETTINGS']), exist_ok=True)
    return autoplay.start(['--frames', '200000'] + list(extra), log_path=os.path.join(out, name + '.log'), env_extra=env, card=card)


def at_world_menu(s):
    return s.scene == 5 and s.get('hub', '').startswith('0,')


def hub(out, mods):
    g = start(out, 'hub', ['--mods-dir', mods])
    try:
        g.pending.append('CHEAT on')
        g.wait_until(lambda s: s.f >= 600, what='the title screen')
        g.pending.append('CHEAT mission:y23,levels=auto')
        s = g.wait_until(lambda s: s.scene == 5, max_frames=4000, what='the hub after the jump')
        check(int(s.get('story', -1)) == 0 and int(s.get('mission', -1)) == 22,
              'hub: the Cheats tab\'s mission op starts y23, the new mission (story %s, mission index %s)' % (s.get('story'), s.get('mission')))
        g.wait(40)
        g.shot(os.path.join(out, 'hub_title.png'))          # the hub's mission title (the mod's `title`)
        for k in range(4):
            g.wait(60)
            g.shot(os.path.join(out, 'hub_%d.png' % k))
        s = g.press_until(lambda s: s.scene == 1, 'A', every=30, max_frames=40000, what='Team Make Up')
        check(int(s.get('mission', -1)) == 22, 'hub: the new mission\'s hub part ran to its end: Team Make Up opens (%s)' % s.get('own'))
        g.hold('', 60)
        g.press_until(at_world_menu, 'B', every=60, max_frames=3000, what='the world map menu')
        g.hold('', 200)
        g.shot(os.path.join(out, 'hub_world_menu.png'))
        s = g.press_until(lambda s: s.scene == 6, 'START', every=60, max_frames=1500, what='the map scene')
        check(int(s.get('mission', -1)) == 22, 'hub: START on the world map menu starts the new mission\'s map')
        # the lines before the briefing wait for A: press it until the conditions window is up
        s = g.press_until(lambda s: s.scene == 6 and popup_active(s), 'A', every=45, max_frames=6000, what='the briefing window')
        g.wait(30)
        g.shot(os.path.join(out, 'map_briefing.png'))
        check(True, 'map: the briefing window opened (screenshot map_briefing.png)')
        g.hold('', 3)
    except TimeoutError as e:
        check(False, 'hub: %s' % e)
        g.shot(os.path.join(out, 'hub_timeout.png'))
    finally:
        if not g.finished:
            g.quit()


def spec(out, mods):
    exe = os.environ.get('YUGIOH_EXE', autoplay.DEFAULT_EXE)
    iso = os.environ.get('YUGIOH_DISC', autoplay.DEFAULT_ISO)
    os.makedirs(os.path.join(out, 'spec'), exist_ok=True)
    env = dict(os.environ)
    env['PORT_SETTINGS'] = os.path.join(out, 'spec', 'yugioh_fk.ini')
    env.setdefault('PORT_WINDOW_POS', '2080,100')
    os.makedirs(os.path.join(out, 'spec', 'nomods'), exist_ok=True)
    base = [exe, '--disc', iso, '--card-dir', os.path.join(out, 'spec'), '--mute', '--windowed', '--frames', '60']
    r = subprocess.run(base + ['--mods-dir', os.path.join(out, 'spec', 'nomods'), '--start-mission', 'y23'], env=env,
                       capture_output=True, text=True, timeout=300)
    err = (r.stderr or '') + (r.stdout or '')
    check(r.returncode != 0 and 'is not a mission' in err, 'spec: without the mod --start-mission y23 is refused (exit %d: %s)' % (
        r.returncode, [ln for ln in err.splitlines() if 'start-mission' in ln][:1]))
    r = subprocess.run(base + ['--mods-dir', mods, '--start-mission', 'y23'], env=env, capture_output=True, text=True, timeout=300)
    err = (r.stderr or '') + (r.stdout or '')
    check(r.returncode == 0 and 'is not a mission' not in err, 'spec: with the mod --start-mission y23 is accepted (exit %d)' % r.returncode)


def clamp(out, card_from):
    os.makedirs(os.path.join(out, 'clamp_nomods'), exist_ok=True)
    g = start(out, 'clamp', ['--mods-dir', os.path.join(out, 'clamp_nomods')], card_from=card_from)
    try:
        g.wait_until(lambda s: s.f >= 400, what='the title')
        g.press('START', after=76)
        g.press('DOWN', after=30)
        g.press('A', after=120)
        g.press('A', after=200)
        s = g.press_until(at_world_menu, 'A', every=60, max_frames=20000, what='the world map menu after LOAD GAME')
        check(int(s.get('story', -1)) == 0 and int(s.get('mission', -1)) == 21,
              'clamp: without the mod the save made in the new mission loads at Yugi\'s last retail mission (mission index %s)' % s.get('mission'))
        g.shot(os.path.join(out, 'clamp_world_menu.png'))
        s = g.press_until(lambda s: s.scene == 6, 'START', every=60, max_frames=1500, what='the map scene')
        check(int(s.get('mission', -1)) == 21, 'clamp: START plays y22 (the map scene runs, mission index %s)' % s.get('mission'))
        g.wait(300)
        g.hold('', 3)
    except TimeoutError as e:
        check(False, 'clamp: %s' % e)
    finally:
        if not g.finished:
            g.quit()
    log = open(os.path.join(out, 'clamp.log'), encoding='utf-8', errors='replace').read()
    check('[save] the save is at mission 23 of story 0' in log, 'clamp: the log says why (the [save] line)')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('flow', choices=('hub', 'spec', 'clamp'))
    ap.add_argument('--out', required=True)
    ap.add_argument('--mods', help='a mods folder with the new mission (make_mission_mod.py)')
    ap.add_argument('--card', help='clamp: a card folder with a save made in the new mission')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    if a.flow == 'hub':
        hub(a.out, a.mods)
    elif a.flow == 'spec':
        spec(a.out, a.mods)
    else:
        clamp(a.out, a.card)
    print('%d failure(s)' % failures)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
