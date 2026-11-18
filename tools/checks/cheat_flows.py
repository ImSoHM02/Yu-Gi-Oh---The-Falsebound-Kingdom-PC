#!/usr/bin/env python3
"""Real-game checks of the cheats and of hold-to-fast-forward (docs/cheats.md, docs/fast-forward.md), on top of the autoplay
controller (tools/autoplay.py, story_play.py). The unit level is `--selftest`; these flows play the game.

    python tools/checks/cheat_flows.py battle --mode off|onehit|invincible|both   # mission 1's first battle with the battle switches
    python tools/checks/cheat_flows.py progress                                   # gold and levels set on the map, mission 1 won, they are still there
    python tools/checks/cheat_flows.py ff                                         # fast forward: ticks per shown frame, the game state, speed after release
    python tools/checks/cheat_flows.py ffaudio                                    # fast forward and the sound driver (WAV dumps)

Environment: YUGIOH_EXE (the build to run), YUGIOH_DISC, and --card (a scratch memory card folder, deleted first). Every run is windowed,
muted and uses --settings with its own file. `battle` and `progress` run unpaced (PORT_TURBO=1); `ff` and `ffaudio` run in real time.
"""
import argparse
import os
import re
import shutil
import struct
import sys
import time

_here = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [_here, os.path.dirname(_here)]  # tools/checks and tools/ (autoplay, story_*)
from story_play import *  # noqa: E402,F401,F403
import story_play  # noqa: E402
import autoplay  # noqa: E402
from autoplay import run, start  # noqa: E402

SCRATCH = os.environ.get('YUGIOH_SCRATCH') or autoplay.scratch_dir('cheats')


class Checks:
    def __init__(self):
        self.failed = 0

    def check(self, ok, what):
        print('[check] %s: %s' % ('PASS' if ok else 'FAIL', what))
        if not ok:
            self.failed += 1


def fresh(path):
    shutil.rmtree(path, ignore_errors=True)
    os.makedirs(path, exist_ok=True)
    return path


def base_args(name, extra=()):
    ini = '%s/%s.ini' % (SCRATCH, name)
    if os.path.exists(ini):
        os.remove(ini)
    return ['--windowed', '--settings', ini] + list(extra)


def cheat(g, *ops):
    for op in ops:
        g.pending.append('CHEAT ' + op)


def cheat_field(s):
    v = s.get('cheat')
    if not v:
        return None
    p = v.split(',')
    return dict(enabled=int(p[0]), invincible=int(p[1]), onehit=int(p[2]), blocked=int(p[3]), one_hits=int(p[4]), actions=int(p[5]))


def at_least(lv, n, first=0):
    """Every monster of the teams in `lv` that exists (and, with first=0, every marshal) is at level n or more."""
    return bool(lv) and all(x >= n for v in lv.values() for x in v[first:] if x > 0)


def levels(s):
    """{team: (marshal, monster, monster, monster)} levels from the lv= field (0 = no monster)."""
    v = s.get('lv')
    out = {}
    if v:
        for item in v.split(','):
            slot, ls = item.split(':')
            out[int(slot)] = tuple(int(x) for x in ls.split('/'))
    return out


# ---- battle ---------------------------------------------------------------------------------------------------------------------

MODES = {
    'off': [],
    'onehit': ['on', 'onehit:1'],
    'invincible': ['on', 'invincible:1'],
    'both': ['on', 'invincible:1', 'onehit:1'],
}


def play_recorded_battle(g, rec, max_frames=30000):
    """battle_play with a record: the six hit point values of every frame of the battle (own 0..2, enemy 3..5; -1 = no monster)."""
    n = 0
    for _ in range(max_frames):
        s = g.state
        if s is None:
            raise RuntimeError('the game ended during the battle')
        if s.scene == 6:
            return s
        pad = ''
        if s.scene == 3:
            hp = s.ints('bhp')
            bat = s.ints('bat')
            if len(hp) == 6:
                rec.append(hp)
            if bat and bat[0] in (0x15, 0x16) and len(hp) == 6:
                base = 3 if bat[0] == 0x16 else 0
                alive = [i for i in range(3) if hp[base + i] > 0] or [0]
                if (n % 40) < 4:
                    pad = TARGET_BUTTON[alive[0]]
            elif (n % 40) < 4:
                pad = 'A'
        elif (n % 40) < 4:
            pad = 'A'
        g.step(pad)
        n += 1
    raise TimeoutError('the battle did not end')


def flow_battle(args, chk):
    ops = MODES[args.mode]
    result = {}

    def script(g):
        boot_to_map(g)
        cheat(g, *ops)
        map_intro(g)
        order_from_base(g, OUR_CASTLE, MAKHAD, teams=(0, 1))
        march_and_fight(g, lambda s: s.scene == 3)
        rec = []
        play_recorded_battle(g, rec)
        result['rec'] = rec
        result['cheat'] = cheat_field(g.state)
        g.wait(5)
    run(script, args=base_args('battle_' + args.mode, ['--frames', str(args.max_frames)]), log_path=args.log or None, card=fresh(args.card), movie='none')
    rec = result['rec']
    chk.check(len(rec) > 100, 'the first battle was recorded (%d frames)' % len(rec))
    own_lost = any(rec[i][k] < rec[i - 1][k] for i in range(1, len(rec)) for k in range(3) if rec[i][k] >= 0 and rec[i - 1][k] >= 0)
    first = rec[0]
    inter = False
    drops_to_zero = 0
    for k in range(3, 6):
        init = first[k]
        for i in range(1, len(rec)):
            v, pv = rec[i][k], rec[i - 1][k]
            if v >= 0 and v not in (init, 0):
                inter = True
            if pv > 0 and v == 0:
                drops_to_zero += 1
    print('[flow] battle %s: own side lost points: %s; enemy values between full and 0: %s; enemy monsters that fell: %d; first %s last %s; cheat %s'
          % (args.mode, own_lost, inter, drops_to_zero, first, rec[-1], result['cheat']))
    chk.check(result['cheat'] is not None or args.mode == 'off', 'the cheat state is reported by the game')
    if args.mode == 'off':
        chk.check(own_lost, 'control: without cheats the player\'s monsters lose points in this battle')
        chk.check(inter, 'control: without cheats the enemy monsters lose points in steps')
    if args.mode in ('invincible', 'both'):
        chk.check(not own_lost, 'invincible: the player\'s monsters never lose hit points (%s)' % rec[-1][:3])
        chk.check(result['cheat'] and result['cheat']['blocked'] > 0, 'invincible: losses were really undone (%s)' % (result['cheat'] and result['cheat']['blocked']))
    if args.mode in ('onehit', 'both'):
        chk.check(not inter, 'one-hit: an enemy monster is never between full and 0 hit points')
        chk.check(drops_to_zero >= 1 and result['cheat'] and result['cheat']['one_hits'] >= 1, 'one-hit: an enemy monster fell to the first hit (%d, counter %s)' % (drops_to_zero, result['cheat'] and result['cheat']['one_hits']))


# ---- gold and levels, through a mission ------------------------------------------------------------------------------------------

def flow_progress(args, chk):
    out = {}

    def script(g):
        boot_to_map(g)
        map_intro(g)
        s0 = g.state
        out['before'] = (s0.get('gold'), levels(s0))
        cheat(g, 'on', 'gold_set:5000', 'monsters:all:30', 'marshals:all:30', 'invincible:1', 'onehit:1')
        g.wait(3)
        s1 = g.state
        out['after'] = (s1.get('gold'), levels(s1), cheat_field(s1))
        if args.shots:
            g.shot(args.shots + '/progress_map_cheated.png')
            g.wait(3)
        order_from_base(g, OUR_CASTLE, MAKHAD, teams=(0, 1))
        s = march_and_fight(g, lambda s: s.scene == 1 and int(s.get('mission', 0)) >= 1)
        out['end'] = (s.get('gold'), levels(s), cheat_field(s), s.get('mission'))
        g.wait(120)
        if args.shots:
            g.shot(args.shots + '/progress_team_menu.png')
            g.wait(3)
        g.wait(5)
    run(script, args=base_args('progress', ['--frames', str(args.max_frames)]), log_path=args.log or None, card=fresh(args.card), movie='none')
    print('[flow] before', out['before'])
    print('[flow] after ', out['after'])
    print('[flow] end   ', out['end'])
    chk.check(out['before'][0] == '1000' or out['before'][0] is not None, 'mission 1 starts with gold %s' % out['before'][0])
    chk.check(out['after'][0] == '5000', 'gold_set: the game reports 5000')
    chk.check(not at_least(out['before'][1], 30), 'before the cheat the teams are below level 30 (%s)' % out['before'][1])
    chk.check(at_least(out['after'][1], 30, first=1), 'monsters:all:30: every monster of the teams is level 30 or more (%s)' % out['after'][1])
    chk.check(out['after'][1][0][0] == 30, "marshals:all:30: the first team's marshal is level 30 (the marshals the story has not unlocked are left alone)")
    chk.check(int(out['end'][3]) >= 1, 'mission 1 was won with the cheats on (mission = %s)' % out['end'][3])
    chk.check(int(out['end'][0]) >= 5000, 'the gold survived the mission (%s)' % out['end'][0])
    chk.check(at_least(out['end'][1], 30, first=1) and out['end'][1][0][0] >= 30, 'the levels survived the battles and the results (%s)' % out['end'][1])


# ---- fast forward ----------------------------------------------------------------------------------------------------------------

def timed(g, ticks, pad=''):
    t0 = time.time()
    for _ in range(ticks):
        g.step(pad)
    return time.time() - t0


def flow_ff(args, chk):
    speed = args.speed
    stats = {}

    def script(g):
        g.wait_until(lambda s: s.f >= 420, what='the title')
        g.wait(30)
        stats['normal'] = timed(g, 60)               # 2 s at 30 ticks per second
        g.pending.append('FF 1')
        g.wait(2)
        stats['ff'] = timed(g, 120)                  # speed times as fast
        stats['ff_state'] = g.state.get('ff')
        g.pending.append('FF 0')
        g.wait(3)
        stats['after'] = timed(g, 60)                # normal again
        g.say('ff flow done')
    run(script, args=base_args('ff', ['--set', 'ff.speed=%d' % speed, '--frames', '3000']), log_path=args.log or '%s/ff_flow.log' % SCRATCH,
        card=fresh(args.card), movie='none', env_extra={'PORT_TURBO': '0'})
    n, f, a = stats['normal'], stats['ff'], stats['after']
    print('[flow] ff x%d: 60 ticks normally %.2f s, 120 ticks fast-forwarded %.2f s (%.1f ticks/s), 60 ticks after the release %.2f s; state ff=%s'
          % (speed, n, f, 120 / f, a, stats['ff_state']))
    chk.check(1.8 < n < 2.4, 'normal speed: 60 ticks take about 2 s (%.2f)' % n)
    chk.check(stats['ff_state'] == str(speed), 'the game reports fast forward at speed %d' % speed)
    chk.check(120 / f > 30 * speed * 0.8, 'fast forward: at least %.0f ticks/s (%.1f)' % (30 * speed * 0.8, 120 / f))
    chk.check(1.8 < a < 2.4, 'after the release: normal speed again at once (%.2f s for 60 ticks)' % a)
    log = open(args.log or '%s/ff_flow.log' % SCRATCH, encoding='utf-8', errors='replace').read()
    line = [l for l in log.splitlines() if l.startswith('[port] fast forward:')]
    print('\n'.join(line))
    m = re.search(r'times, (\d+) ticks run silently, (\d+) groups shown', line[0]) if line else None
    if m:
        silent, groups = int(m.group(1)), int(m.group(2))
        chk.check(groups > 0 and abs(silent - groups * (speed - 1)) <= speed - 1,
                  '%d silent ticks for %d shown frames: %d per shown frame' % (silent, groups, speed - 1))
    else:
        chk.check(False, 'the run printed its fast-forward summary')


def flow_ffpause(args, chk):
    """The pause screen (START on the map) opened while fast forward is held: it must show the picture of that moment, fast forward must not act
    while it is up and must work again after it. The same run without fast forward gives the picture to compare with."""
    shots = args.shots or SCRATCH
    out = {}

    def make_script(tag, ff):
        def script(g):
            boot_to_map(g)
            map_intro(g)
            if ff:
                g.pending.append('FF 1')
            g.wait(40)
            out[tag, 'ff_before'] = g.state.get('ff')
            g.press('START', hold=4)
            g.wait(30)
            out[tag, 'paused'] = g.state.get('paused')
            out[tag, 'ff_paused'] = g.state.get('ff')
            g.shot('%s/ffpause_%s_paused.png' % (shots, tag))
            g.wait(3)
            g.press('START', hold=4)
            g.wait(30)
            out[tag, 'paused_after'] = g.state.get('paused')
            out[tag, 'ff_after'] = g.state.get('ff')
            g.shot('%s/ffpause_%s_after.png' % (shots, tag))
            g.wait(3)
        return script
    for tag, ff in (('plain', False), ('ff', True)):
        run(make_script(tag, ff), args=base_args('ffpause_' + tag, ['--set', 'ff.speed=%d' % args.speed, '--frames', '40000']),
            log_path='%s/ffpause_%s.log' % (SCRATCH, tag), card=fresh(args.card), movie='none')
    print('[flow]', {k: v for k, v in out.items()})
    chk.check(out['ff', 'ff_before'] == str(args.speed), 'on the map with the key held: fast forward at speed %d' % args.speed)
    chk.check(out['ff', 'paused'] == '1' and out['plain', 'paused'] == '1', 'START opens the pause screen (with and without fast forward)')
    chk.check(out['ff', 'ff_paused'] is None, 'fast forward does not act on the pause screen')
    chk.check(out['ff', 'paused_after'] is None and out['ff', 'ff_after'] == str(args.speed), 'START closes it, and fast forward (key still held) is on again')
    try:
        from PIL import Image, ImageChops
        for which in ('paused', 'after'):
            a = Image.open('%s/ffpause_plain_%s.png' % (shots, which)).convert('RGB')
            b = Image.open('%s/ffpause_ff_%s.png' % (shots, which)).convert('RGB')
            diff = ImageChops.difference(a, b)
            n = sum(1 for px in diff.getdata() if max(px) > 8)
            print('[flow] pause screens (%s): %d of %d pixels differ by more than 8' % (which, n, a.size[0] * a.size[1]))
            if which == 'paused':
                chk.check(n < 0.02 * a.size[0] * a.size[1], 'the pause screen opened under fast forward shows the same picture as without it (%d pixels differ)' % n)
    except ImportError:
        print('[flow] PIL is not installed: compare the two pause screenshots by eye')


def state_key(s):
    """The game state at a frame, from the numbers the state line carries (not the host-time ones)."""
    keys = ('scene', 'bat', 'bhp', 'ben', 'gd', 'u0', 'u1', 'hp0', 'hub', 'title', 'map')
    return {k: s.get(k) for k in keys if s.get(k) is not None}


def flow_ffstate(args, chk):
    """The game's logic is not changed by fast forward: the same pad gives the same state at the same tick, with and without it."""
    snaps = {}
    target = 2100

    def make_script(tag, ff_window):
        def script(g):
            while g.state is not None and g.state.f < target:
                if ff_window and g.state.f == ff_window[0]:
                    g.pending.append('FF 1')
                if ff_window and g.state.f == ff_window[1]:
                    g.pending.append('FF 0')
                if g.state.f in (1500, 1800, 2000, target - 1):
                    snaps[(tag, g.state.f)] = state_key(g.state)
                g.step('')
            g.say('done')
        return script

    for tag, window in (('plain', None), ('ff', (1600, 1790))):
        run(make_script(tag, window), args=base_args('ffstate_' + tag, ['--set', 'ff.speed=%d' % args.speed, '--frames', str(target + 10)]),
            log_path='%s/ffstate_%s.log' % (SCRATCH, tag), card=fresh(args.card), movie='none', env_extra={'PORT_SEED': '1'})
    for f in (1500, 1800, 2000, target - 1):
        a, b = snaps.get(('plain', f)), snaps.get(('ff', f))
        chk.check(a is not None and a == b, 'tick %d: the game state is identical with and without fast forward in ticks 1600..1790 (%s)' % (f, 'same' if a == b else '%s != %s' % (a, b)))
    mid = snaps.get(('ff', 1800))
    chk.check(mid is not None and mid.get('scene') == '3', 'the compared stretch is a battle (the idle title\'s demo): scene %s' % (mid or {}).get('scene'))


def wav_frames(path):
    with open(path, 'rb') as f:
        h = f.read(44)
        size = os.path.getsize(path)
    return (size - 44) // 4, h


def flow_ffgen(args, chk):
    """Fast forward with frame generation (graphics.fps = 120, four presents per tick in an unpaced run): while the key is held nothing is interpolated or
    repeated: the silent ticks are dropped and the shown tick of a group is presented once, live; outside the held stretch the layer presents four frames
    per tick as before."""
    speed = args.speed

    def script(g):
        g.wait_until(lambda s: s.f >= 500, what='the title')
        g.wait_until(lambda s: s.f >= 600, what='tick 600')
        g.pending.append('FF 1')
        g.wait_until(lambda s: s.f >= 800, what='tick 800')
        g.pending.append('FF 0')
        g.wait_until(lambda s: s.f >= 1000, what='tick 1000')
    log = '%s/ffgen.log' % SCRATCH
    run(script, args=base_args('ffgen', ['--set', 'ff.speed=%d' % speed, '--set', 'graphics.fps=120', '--set', 'graphics.interpolation=true', '--frames', '1010']),
        log_path=log, card=fresh(args.card), movie='none')
    text = open(log, encoding='utf-8', errors='replace').read()
    m = re.search(r'fast forward: (\d+) times, (\d+) ticks run silently, (\d+) groups shown \((\d+) ticks\), (\d+) silent ticks shown after all', text)
    g = re.search(r'frame generation: (\d+) frames presented for (\d+) ticks \(([\d.]+) per tick\)', text)
    n = re.search(r'ran (\d+) frames', text)
    print('[flow]', m.group(0) if m else None, '|', g.group(0) if g else None, '|', n.group(0) if n else None)
    chk.check(bool(m and g and n), 'the run printed its fast-forward and frame generation summaries')
    if not (m and g and n):
        return
    silent, groups, forced = int(m.group(2)), int(m.group(3)), int(m.group(5))
    presents, held, total = int(g.group(1)), int(g.group(2)), int(n.group(1))
    chk.check(silent == groups * (speed - 1) or abs(silent - groups * (speed - 1)) < speed, '%d silent ticks, %d shown: %d per shown frame' % (silent, groups, speed - 1))
    chk.check(held == total - silent - groups - forced, 'frame generation held back only the ordinary ticks: %d of %d (%d silent, %d shown live)' % (held, total, silent, groups))
    chk.check(presents == 4 * held, 'four frames per ordinary tick as before (%d presents for %d ticks); none for the fast-forwarded ones' % (presents, held))


def flow_menushots(args, chk):
    """Screenshots of the Cheats tab (off, on, after the actions), the Controls tab's fast-forward section, the Enhancements tab and the indicator, over the
    map of mission 1. The map scene is reached at the same frame in every run (unpaced, fixed inputs), so the menu script's frames are fixed."""
    shots = args.shots or SCRATCH
    ms = '7720:open,7720:tab=cheats,7800:tab=controls,7840:tab=enhancements,7900:close'

    def script(g):
        boot_to_map(g)
        map_intro(g)
        chk.check(g.state.f < 7720, 'the map scene is up before the menu opens (frame %d)' % g.state.f)
        g.wait_until(lambda s: s.f >= 7735, what='the Cheats tab')
        g.shot(shots + '/menu_cheats_off.png')
        g.wait(1)
        cheat(g, 'on')
        g.wait(8)
        g.shot(shots + '/menu_cheats_on.png')
        g.wait(1)
        cheat(g, 'gold_set:5000', 'monsters:all:30')
        g.wait(12)
        g.shot(shots + '/menu_cheats_after.png')
        g.wait_until(lambda s: s.f >= 7805, what='the Controls tab')
        g.shot(shots + '/menu_controls_ff.png')
        g.wait_until(lambda s: s.f >= 7845, what='the Enhancements tab')
        g.shot(shots + '/menu_enhancements.png')
        g.wait(1)
        g.pending.append('FF 1')
        g.wait(12)
        g.shot(shots + '/menu_ff_indicator_menu.png')
        g.wait_until(lambda s: s.f >= 7905, what='the menu closed')
        g.shot(shots + '/menu_ff_indicator.png')
        g.wait(2)
    run(script, args=base_args('menushots', ['--menu-script', ms, '--frames', '8100', '--set', 'ff.speed=4']), log_path='%s/menushots.log' % SCRATCH,
        card=fresh(args.card), movie='none')


def flow_ffsoak(args, chk):
    """Random pad input (buttons and sticks, START included: the pause screen) through story mode's first mission and on, with fast forward flipped on and off at
    random and cheats switched on and off and used at random: the game must keep running, and the fast-forward and cheat counters must make sense."""
    import random
    rng = random.Random(args.seed)
    buttons = ['A', 'B', 'X', 'Y', 'Z', 'L', 'R', 'START', 'UP', 'DOWN', 'LEFT', 'RIGHT']
    ops = ['on', 'gold_set:777', 'gold_add:1000', 'monsters:all:50', 'monsters:teams:20', 'marshals:all:40', 'invincible:1', 'invincible:0', 'onehit:1', 'onehit:0', 'off']
    seen = {'scenes': {}, 'ff_ticks': 0, 'speeds': set()}

    def script(g):
        boot_to_map(g)
        map_intro(g)
        order_from_base(g, OUR_CASTLE, MAKHAD, teams=(0, 1))
        start = g.state.f
        n = 0
        pad = ''
        pad_until = 0
        ff_on = False
        while g.state is not None and g.state.f - start < args.frames:
            s = g.state
            seen['scenes'][s.scene] = seen['scenes'].get(s.scene, 0) + 1
            if s.get('ff'):
                seen['ff_ticks'] += 1
                seen['speeds'].add(s.get('ff'))
            if n % 200 == 0 and rng.random() < 0.5:
                ff_on = not ff_on
                g.pending.append('FF %d' % (1 if ff_on else 0))
            if n % 1500 == 0:
                cheat(g, rng.choice(ops))
            if n >= pad_until:
                if rng.random() < args.chaos:
                    if rng.random() < 0.5:
                        pad = rng.choice(buttons)
                    else:
                        pad = 'LX=%d LY=%d' % (rng.choice([-100, -50, 0, 50, 100]), rng.choice([-100, -50, 0, 50, 100]))
                    pad_until = n + rng.choice([4, 4, 8, 20])
                else:
                    pad = ''
                    if (n % 40) < 4 and (s.scene in (5, -2, 1, 3) or (s.scene == 6 and (s.map_mode in (3, 9, 4) or popup_active(s)))):
                        pad = 'A'
                    pad_until = n + 1
            g.step(pad)
            n += 1
        s = g.state
        print('[ffsoak] %d frames, scenes %s, %d ticks with fast forward on (speeds %s); last: %s' % (g.frames, seen['scenes'], seen['ff_ticks'], sorted(seen['speeds']), s.raw[:160] if s else 'the game ended'))
        chk.check(s is not None, 'the game is still running after %d frames with random fast forward, cheats and input' % args.frames)
        chk.check(seen['ff_ticks'] > 1000, 'fast forward was on for a good part of the run (%d ticks)' % seen['ff_ticks'])
        g.wait(5)
    run(script, args=base_args('ffsoak', ['--set', 'ff.speed=%d' % args.speed, '--frames', str(args.frames + 60000)]), log_path='%s/ffsoak.log' % SCRATCH,
        card=fresh(args.card), movie='none')
    text = open('%s/ffsoak.log' % SCRATCH, encoding='utf-8', errors='replace').read()
    for line in text.splitlines():
        if line.startswith('[port] fast forward') or line.startswith('[port] cheats') or line.startswith('[port] ran'):
            print(line)
    chk.check('crash' not in text.lower().split('[port] ran')[-1][:200] and '[port] ran' in text, 'the run ended normally (no crash report)')


def flow_ffaudio(args, chk):
    """The sound driver keeps its place while the mixer is off: on the map scene (its music plays on), the audio after a fast-forwarded stretch is the
    audio of a run that did not skip, at the same game time; the fast-forwarded stretch is missing from the dump (nothing is mixed)."""
    import numpy as np
    wavs = {}
    marks = {}
    ff_ticks = 240

    def make_script(tag, ff):
        def script(g):
            boot_to_map(g)
            map_intro(g)
            g.wait(120)
            marks[tag, 'on'] = g.state.f
            if ff:
                g.pending.append('FF 1')
            g.wait(ff_ticks)
            marks[tag, 'off'] = g.state.f
            if ff:
                g.pending.append('FF 0')
            g.wait(400)
            marks[tag, 'end'] = g.state.f
            g.say('done')
        return script
    for tag, ff in (('plain', False), ('ff', True)):
        wav = '%s/ffaudio_%s.wav' % (SCRATCH, tag)
        if os.path.exists(wav):
            os.remove(wav)
        run(make_script(tag, ff), args=base_args('ffaudio_' + tag, ['--set', 'ff.speed=%d' % args.speed, '--audio-wav', wav]),
            log_path='%s/ffaudio_%s.log' % (SCRATCH, tag), card=fresh(args.card), movie='none')
        wavs[tag] = wav
    npl, _ = wav_frames(wavs['plain'])
    nff, _ = wav_frames(wavs['ff'])
    per_tick = 32000.0 / 30.0
    print('[flow] marks %s' % marks)
    print('[flow] dump lengths: plain %d frames, fast-forwarded %d frames (%.2f s less); %d ticks fast-forwarded (%.2f s)' % (npl, nff, (npl - nff) / 32000.0, ff_ticks, ff_ticks / 30.0))
    chk.check(npl > 0 and nff > 0, 'both runs wrote a dump')
    chk.check(abs((npl - nff) - ff_ticks * per_tick) < 4 * per_tick, 'the dump of the fast-forwarded run lacks the mixing of the %d ticks (%.2f s of %.2f s expected)' % (ff_ticks, (npl - nff) / 32000.0, ff_ticks / 30.0))
    a = np.fromfile(wavs['plain'], dtype='<i2', offset=44).reshape(-1, 2)
    b = np.fromfile(wavs['ff'], dtype='<i2', offset=44).reshape(-1, 2)
    start = npl - marks['plain', 'end'] * per_tick       # where in the dump game tick 0 would be
    cut = int(start + marks['ff', 'on'] * per_tick)
    chk.check(np.array_equal(a[:cut - 2 * 1067], b[:cut - 2 * 1067]), 'before the key the dump is bit for bit the plain run\'s (%d sample frames)' % (cut - 2 * 1067))
    # Both runs end at the same game tick, so the fast-forwarded dump's sample i is the plain dump's sample i + (the missing samples): everything the
    # driver mixes after the release must be the same sound at the same game time, if its state was kept exactly.
    off = npl - nff
    post_a = a[cut + off:]
    post_b = b[cut:]
    n = min(len(post_a), len(post_b))
    diff = np.nonzero(np.any(post_a[:n] != post_b[:n], axis=1))[0]
    first = int(diff[0]) if len(diff) else -1
    tail = n - 12 * 32000
    last = int(diff[-1]) if len(diff) else -1
    worst = int(np.max(np.abs(post_a[:n].astype(np.int32) - post_b[:n].astype(np.int32)))) if n else 0
    print('[flow] after the release (%d sample frames): %d differ (the first at %d, the last at %d = %.1f ms after the cut; the largest difference %d of 32768); rms %.0f' % (
        n, len(diff), first, last, last / 32.0, worst, np.sqrt(np.mean(post_b[:n].astype(np.float64) ** 2))))
    chk.check(n > 10 * 32000 and np.sqrt(np.mean(post_b[:n].astype(np.float64) ** 2)) > 500, 'there is music to compare after the release (%.1f s)' % (n / 32000.0))
    chk.check(len(diff) < 2000 and last < 4000, 'after the release the sound is the plain run\'s at the same game time, but for the first %.0f ms (the ADPCM decoder resumes without its history)' % (last / 32.0))
    chk.check(np.array_equal(post_a[last + 1:n], post_b[last + 1:n]), 'everything after that is bit for bit the same (%.1f s)' % ((n - last - 1) / 32000.0))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('flow', choices=['battle', 'progress', 'ff', 'ffpause', 'ffgen', 'ffstate', 'ffaudio', 'menushots', 'ffsoak'])
    ap.add_argument('--mode', choices=sorted(MODES), default='both')
    ap.add_argument('--speed', type=int, default=4)
    ap.add_argument('--card', default=SCRATCH + '/card_flows', help='scratch memory card folder; deleted first (never your own card)')
    ap.add_argument('--shots', default='')
    ap.add_argument('--log', default='')
    ap.add_argument('--max-frames', type=int, default=200000)
    ap.add_argument('--frames', type=int, default=40000, help='ffsoak: game frames')
    ap.add_argument('--chaos', type=float, default=0.3, help='ffsoak: chance per input slot of a random button or stick')
    ap.add_argument('--seed', type=int, default=20261013)
    args = ap.parse_args()
    if args.shots:
        os.makedirs(args.shots, exist_ok=True)
    os.makedirs(SCRATCH, exist_ok=True)
    chk = Checks()
    {'battle': flow_battle, 'progress': flow_progress, 'ff': flow_ff, 'ffpause': flow_ffpause, 'ffgen': flow_ffgen, 'menushots': flow_menushots, 'ffsoak': flow_ffsoak, 'ffstate': flow_ffstate, 'ffaudio': flow_ffaudio}[args.flow](args, chk)
    print('%d check(s) failed' % chk.failed)
    sys.exit(1 if chk.failed else 0)


if __name__ == '__main__':
    main()
