#!/usr/bin/env python3
"""Real-game checks of the cheats and of hold-to-fast-forward (port/docs/cheats.md, port/docs/fast-forward.md), on top of the autoplay
controller (port/tools/autoplay.py, story_play.py). The unit level is `--selftest`; these flows play the game.

    python port/tools/cheat_flows.py battle --mode off|onehit|invincible|both   # mission 1's first battle with the battle switches
    python port/tools/cheat_flows.py progress                                   # gold and levels set on the map, mission 1 won, they are still there
    python port/tools/cheat_flows.py ff                                         # fast forward: ticks per shown frame, the game state, speed after release
    python port/tools/cheat_flows.py ffaudio                                    # fast forward and the sound driver (WAV dumps)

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

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from story_play import *  # noqa: E402,F401,F403
import story_play  # noqa: E402
from autoplay import run, start  # noqa: E402

SCRATCH = os.environ.get('YUGIOH_SCRATCH', '<home>/AppData/Local/Temp/ps/fbkcheat_run')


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


def levels(s):
    """{slot: (l0, l1, l2)} from the lv= field."""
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
    chk.check(all(min(v) >= 30 for v in out['after'][1].values() if any(v)), 'monsters:all:30: every monster of the built teams is level 30 or more (%s)' % out['after'][1])
    chk.check(int(out['end'][3]) >= 1, 'mission 1 was won with the cheats on (mission = %s)' % out['end'][3])
    chk.check(int(out['end'][0]) >= 5000, 'the gold survived the mission (%s)' % out['end'][0])
    chk.check(all(min(v) >= 30 for v in out['end'][1].values() if any(v)), 'the levels survived the battles (%s)' % out['end'][1])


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


def flow_ffaudio(args, chk):
    """The sound driver keeps its place while the mixer is off: the audio after a fast-forwarded stretch is the audio of a run that did not skip,
    at the same game time; the fast-forwarded stretch is missing from the dump (nothing is mixed)."""
    import numpy as np
    wavs = {}

    def make_script(tag, ff):
        def script(g):
            g.wait_until(lambda s: s.f >= 420, what='the title')
            while g.state is not None and g.state.f < 900:
                if ff and g.state.f == 500:
                    g.pending.append('FF 1')
                if ff and g.state.f == 700:
                    g.pending.append('FF 0')
                g.step('')
            g.say('done')
        return script
    for tag, ff in (('plain', False), ('ff', True)):
        wav = '%s/ffaudio_%s.wav' % (SCRATCH, tag)
        if os.path.exists(wav):
            os.remove(wav)
        run(make_script(tag, ff), args=base_args('ffaudio_' + tag, ['--set', 'ff.speed=%d' % args.speed, '--audio-wav', wav, '--frames', '910']),
            log_path='%s/ffaudio_%s.log' % (SCRATCH, tag), card=fresh(args.card), movie='none', env_extra={'PORT_SEED': '1'})
        wavs[tag] = wav
    npl, _ = wav_frames(wavs['plain'])
    nff, _ = wav_frames(wavs['ff'])
    per_tick = 32000 // 30
    print('[flow] dump lengths: plain %d frames, fast-forwarded %d frames (%.2f s less); 200 ticks fast-forwarded' % (npl, nff, (npl - nff) / 32000.0))
    chk.check(npl > 0 and nff > 0, 'both runs wrote a dump')
    chk.check(abs((npl - nff) - 200 * per_tick) < 4 * per_tick, 'the dump of the fast-forwarded run lacks the mixing of the 200 ticks (%.2f s of %.2f s expected)' % ((npl - nff) / 32000.0, 200 / 30.0))
    a = np.fromfile(wavs['plain'], dtype='<i2', offset=44)
    b = np.fromfile(wavs['ff'], dtype='<i2', offset=44)
    n_pre = min(len(a), len(b))
    pre = 200 * 2 * per_tick  # the first stretch is before the key (tick 500 of 420.. is mixed identically): compare 3 s before it
    # before the key: identical
    cut = (500 - 420) * 2 * per_tick
    chk.check(np.array_equal(a[:cut], b[:cut]), 'before the key the dump is bit for bit the plain run\'s (%d samples)' % cut)
    # after the key: the plain run's samples from tick 700 on equal the fast-forwarded run's samples from the cut on (up to the first frames: ADPCM history)
    ta = a[(700 - 420) * 2 * per_tick:]
    tb = b[cut:]
    m = min(len(ta), len(tb)) - 2 * per_tick
    if m > 0:
        skip = 2 * 2 * per_tick
        x = ta[skip:m].astype(np.float64)
        y = tb[skip:m].astype(np.float64)
        corr = float(np.dot(x, y) / (np.linalg.norm(x) * np.linalg.norm(y) + 1e-9))
        print('[flow] after the release the dump correlates with the plain run\'s at the same game time: %.5f' % corr)
        chk.check(corr > 0.99, 'after the release the music is where it would have been (correlation %.5f)' % corr)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('flow', choices=['battle', 'progress', 'ff', 'ffstate', 'ffaudio'])
    ap.add_argument('--mode', choices=sorted(MODES), default='both')
    ap.add_argument('--speed', type=int, default=4)
    ap.add_argument('--card', default=SCRATCH + '/card_flows', help='scratch memory card folder; deleted first (never your own card)')
    ap.add_argument('--shots', default='')
    ap.add_argument('--log', default='')
    ap.add_argument('--max-frames', type=int, default=200000)
    args = ap.parse_args()
    if args.shots:
        os.makedirs(args.shots, exist_ok=True)
    os.makedirs(SCRATCH, exist_ok=True)
    chk = Checks()
    {'battle': flow_battle, 'progress': flow_progress, 'ff': flow_ff, 'ffstate': flow_ffstate, 'ffaudio': flow_ffaudio}[args.flow](args, chk)
    print('%d check(s) failed' % chk.failed)
    sys.exit(1 if chk.failed else 0)


if __name__ == '__main__':
    main()
