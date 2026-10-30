#!/usr/bin/env python3
"""The glitch bot (port/docs/glitchbot.md): frame-indexed replays of the PC build, the determinism check, and the invariant checker.

    glitchbot.py record  --driver D --out run.fkr [--name N] [--movie]      plays a built-in driver live and records it (replay + trace)
    glitchbot.py replay  run.fkr [--runs 3] [--paced] [--name N]            replays it in fresh processes and compares every frame
    glitchbot.py compare a.trace b.trace                                    the first frame where two traces differ, and the fields
    glitchbot.py invariants LOG [LOG ...] [--iso ISO] [--json out.json]     checks the state lines of any --autoplay log (invariants.py)

Drivers (all through the game's own screens, story_play.py's helpers):
    title         no input: power-on, the opening movie (with --movie), the title and its battle demo, --frames frames
    newgame       NEW GAME (Yugi), the first story segment, Team Make Up, the world map menu, START, the map intro, team 0 sent to Makhad,
                  the battles of mission 1 played with A, until --frames frames
    mission:XNN   --start-mission XNN (mission-select.md), then like newgame from the Team Make Up menu (Yugi's missions only: team 0 to
                  the first enemy base is mission 1's route, other missions only idle on the map)

A replay is the list of lines the controller sent per frame (PAD, CHEAT, MOUSE...) from the process start; its trace holds per frame
the frame number, the scene, the HSD_Rand state, the retrace count, the GameData CRC and a digest of the whole state line.
"""
import argparse
import json
import os
import sys
import time

import gb_common as gb

sys.path.insert(0, os.path.join(gb.HERE, '..'))
import story_play as sp  # noqa: E402


def drive_slow(g, frames, margin=400, title_margin=150, fight=False):
    """NEW GAME with a margin of `margin` idle frames after every screen is up, so that the same tape still works where loads take
    longer (the console): movie skipped, NEW GAME, Yugi, the first story segment (A every 30 frames), the world map menu, START, the
    map intro (A every 40 frames), then idle."""
    def title_state(s):
        return int(s.get('title', '-1').split(',')[0])
    # START skips the opening movie from its frame 240; the console starts the movie about 60 frames later, so the skip waits to 600
    g.wait_until(lambda s: s.f >= 600, what='frame 600')
    g.press('START')
    g.wait_until(lambda s: s.scene == 8 and title_state(s) == 3, what='PUSH START after the movie')
    g.wait(title_margin)
    for _ in range(3):                         # PUSH START, NEW GAME, STORY (each screen up, then the margin)
        before = title_state(g.state)
        g.press('START' if _ == 0 else 'A')
        g.wait_until(lambda s: title_state(s) != before, max_frames=3000, what='the next title screen')
        g.wait(title_margin)
    g.wait_until(lambda s: title_state(s) == 14, what='the hero select')
    g.wait(title_margin)
    g.press('A')                               # Yugi
    g.press_until(lambda s: s.scene == 1, 'A', every=30, what='the Team Make Up menu')
    g.wait(margin)
    g.press_until(lambda s: s.scene == 5 and s.get('hub', '').startswith('0,'), 'B', every=60, what='the world map menu')
    g.wait(margin + 200)
    g.press('START')
    g.wait_until(lambda s: s.scene == 6, what='the map scene')
    g.wait(margin)
    g.press_until(lambda s: s.map_mode == 0 and s.map_phase == 0 and s.get('hover', '0.0.0') != '0.0.0', 'A', every=40, what='the free cursor')
    if fight:
        g.wait(margin)
        sp.order_from_base(g, sp.OUR_CASTLE, sp.MAKHAD, teams=(0,))
        try:
            sp.march_and_fight(g, lambda s: s.f >= frames, max_frames=frames)
        except (TimeoutError, RuntimeError) as e:
            print('driver stopped: %s' % e)
    g.hold('', max(0, frames - g.state.f))


def drive(g, driver, frames):
    if driver in ('slow', 'slowfight'):
        drive_slow(g, frames, fight=driver == 'slowfight')
        return
    if driver == 'title':
        g.hold('', frames)
        return
    if driver == 'newgame':
        if g.movie_on:
            # with the opening movie: START skips it at frame 600 (the console starts the movie about 60 frames later than the PC and
            # ignores START before the movie's frame 240, so the PC's earliest skip at 420 would be lost there), then PUSH START
            g.wait_until(lambda s: s.f >= 600, what='frame 600')
            g.press('START', after=120)
        sp.SKIP_MOVIE = False
        sp.boot_to_hub(g)
        sp.story_to_team_menu(g)
    elif driver.startswith('mission:'):
        g.press_until(lambda s: s.scene == 1, 'A', every=30, what='the Team Make Up menu after --start-mission')
    elif driver == 'load':
        # LOAD GAME of the card's save (story_run.py's load_from_title), then START at the world map menu
        g.wait_until(lambda s: s.f >= 400, what='the title')
        g.press('START', after=76)
        g.press('DOWN', after=30)
        g.press('A', after=120)
        g.press('A', after=200)
        g.press_until(lambda s: s.scene == 5 and s.get('hub', '').startswith('0,'), 'A', every=60, what='the world map menu')
        g.wait(200)
        g.press_until(lambda s: s.scene == 6, 'START', every=60, what='the map scene')
        sp.map_intro(g)
        try:
            sp.march_and_fight(g, lambda s: s.f >= frames, max_frames=frames)
        except (TimeoutError, RuntimeError) as e:
            print('driver stopped: %s' % e)
        return
    else:
        raise SystemExit('unknown driver %s' % driver)
    sp.team_menu_to_map(g)
    sp.map_intro(g)
    if driver == 'newgame' or driver == 'mission:y01':
        sp.order_from_base(g, sp.OUR_CASTLE, sp.MAKHAD, teams=(0,))
    try:
        sp.march_and_fight(g, lambda s: s.f >= frames, max_frames=frames)
    except (TimeoutError, RuntimeError) as e:
        print('driver stopped: %s' % e)


def cmd_record(a):
    args = []
    if a.driver.startswith('mission:'):
        args = ['--start-mission', a.driver.split(':', 1)[1]]
    name = a.name or 'rec_' + os.path.splitext(os.path.basename(a.out))[0]
    t0 = time.time()
    g = gb.start(name, args, movie='' if a.movie else 'none', card_from=a.card)
    g.movie_on = a.movie
    try:
        drive(g, a.driver, a.frames)
    finally:
        g.quit()
    meta = {'rec_name': name, 'args': args, 'movie': 'on' if a.movie else 'none', 'driver': a.driver, 'card': a.card, 'clamp': gb.CLAMP,
            'note': 'recorded %s by glitchbot.py record' % time.strftime('%Y-%m-%d %H:%M')}
    gb.save_replay(a.out, g.tape, meta)
    gb.save_trace(os.path.splitext(a.out)[0] + '.trace', g.trace)
    print('recorded %d frames in %.0f s: %s (+ .trace); log %s' % (len(g.tape), time.time() - t0, a.out, os.path.join(g.run_dir, 'log.txt')))


def compare(ta, tb, label='', show=None):
    """First differing frame of two traces; returns (frames compared, first difference or None)."""
    n = min(len(ta), len(tb))
    for i in range(n):
        x, y = ta[i], tb[i]
        if (x['f'], x['scene'], x['rng'], x['ret'], x['gd'], x['h']) != (y['f'], y['scene'], y['rng'], y['ret'], y['gd'], y['h']):
            return n, i
    return n, None


def field_diff(log_a, log_b, frame):
    """The tokens of the state line of `frame` that differ between two logs."""
    def line(p):
        for l in open(p, encoding='utf-8', errors='replace'):
            if l.startswith('@S f=%d ' % frame):
                return dict(t.split('=', 1) for t in l.split()[1:] if '=' in t)
        return {}
    la, lb = line(log_a), line(log_b)
    return {k: (la.get(k), lb.get(k)) for k in sorted(set(la) | set(lb)) if la.get(k) != lb.get(k)}


def cmd_replay(a):
    meta, tape = gb.load_replay(a.replay)
    ref_path = os.path.splitext(a.replay)[0] + '.trace'
    ref = gb.load_trace(ref_path) if os.path.exists(ref_path) else None
    results = []
    for r in range(a.runs):
        name = (a.name or 'rep') + '_%d' % (r + 1)
        t0 = time.time()
        g = gb.start(name, gb.replay_args(meta), card_from=meta.get('card'), movie='' if meta.get('movie') == 'on' else 'none',
                     turbo=not a.paced)
        try:
            gb.play_tape(g, tape)
        finally:
            g.quit()
        tr = g.trace
        gb.save_trace(os.path.join(g.run_dir, 'replay.trace'), tr)
        res = {'run': r + 1, 'frames': len(tr), 'seconds': round(time.time() - t0, 1), 'last': tr[-1] if tr else None}
        if ref:
            n, i = compare(ref, tr)
            res['compared'] = n
            res['first_diff'] = None if i is None else ref[i]['f']
            if i is not None:
                rec_log = os.path.join(gb.DEFAULT_WORK, 'runs', meta.get('rec_name', ''), 'log.txt')
                res['ref'] = ref[i]
                res['got'] = tr[i]
                if os.path.exists(rec_log):
                    res['fields'] = field_diff(rec_log, os.path.join(g.run_dir, 'log.txt'), ref[i]['f'])
        results.append(res)
        print(json.dumps(res))
    same = all(r.get('first_diff') is None for r in results) if ref else None
    print('replay %s: %d runs, every frame identical to the recording: %s' % (a.replay, a.runs, same))


def draw_events(rows):
    """rows: [(frame, state, retraces)] -> [(frame whose logic drew, draws)] from the state steps between consecutive frames."""
    import rng_predict as rp
    out = []
    for (f0, s0, t0), (f1, s1, t1) in zip(rows, rows[1:]):
        x, n = s0, 0
        while x != s1 and n < 200000:
            x = rp.step(x)
            n += 1
        d = n - (t1 - t0)
        if d:
            out.append((f0, d))
    return out


def cmd_console(a):
    """PC trace against a console trace (gb_dolphin.py): frames with the same HSD_Rand state, the first difference, and the draw
    events of both matched in order (a lag is the console doing the same draws some frames later)."""
    sys.path.insert(0, os.path.join(gb.ROOT, 'tools'))
    pc = [(r['f'], int(r['rng'], 16), r['ret'], r['scene']) for r in gb.load_trace(a.pc)]
    con = []
    con_scene = []   # (frame, scene, title state)
    for l in open(a.console):
        p = l.split()
        con.append((int(p[0]), int(p[1], 16), int(p[2])))
        if len(p) > 4:
            con_scene.append((int(p[0]), int(p[3]), int(p[4])))
    cmap = {f: (st, ret) for f, st, ret in con}
    same = 0
    first = None
    for f, st, ret, sc in pc:
        if f in cmap:
            if cmap[f][0] == st:
                same += 1
            elif first is None:
                first = (f, sc)
    print('PC frames %d, console frames %d; same state on %d frames; first difference at frame %s (PC scene %s)' % (
        len(pc), len(con), same, first[0] if first else None, first[1] if first else None))
    if any(cmap[f][1] != ret for f, st, ret, sc in pc if f in cmap):
        bad = [(f, ret, cmap[f][1]) for f, st, ret, sc in pc if f in cmap and cmap[f][1] != ret][:3]
        print('retrace counts differ: %s' % bad)
    lim = a.frames or 10 ** 9
    ep = draw_events([(f, st, ret) for f, st, ret, sc in pc if f <= lim])
    ec = draw_events([x for x in con if x[0] <= lim])
    scene = {f: sc for f, st, ret, sc in pc}
    # scene and title-state changes on both (the PC's title state from the recording's log)
    pcs = []
    meta_log = os.path.join(os.path.dirname(a.pc), '..', 'runs', 'rec_' + os.path.splitext(os.path.basename(a.pc))[0], 'log.txt')
    if os.path.exists(meta_log):
        for l in open(meta_log, encoding='utf-8', errors='replace'):
            if l.startswith('@S '):
                kv = dict(t.split('=', 1) for t in l.split()[1:] if '=' in t)
                pcs.append((int(kv['f']), int(kv['scene']), int(kv.get('title', '-1').split(',')[0])))
    if pcs and con_scene:
        def changes(rows):
            out, last = [], None
            for f, sc, ts in rows:
                if f > lim:
                    break
                if sc != 8:
                    ts = -1      # the title state is only meaningful in the title scene
                if (sc, ts) != last:
                    out.append((f, sc, ts))
                    last = (sc, ts)
            return out
        cp, cc = changes(pcs), changes(con_scene)
        print('scene/title-state changes (frame scene.titlestate): PC %d, console %d' % (len(cp), len(cc)))
        for k in range(min(a.show, max(len(cp), len(cc)))):
            x = cp[k] if k < len(cp) else None
            y = cc[k] if k < len(cc) else None
            print('  PC %-16s console %-16s %s' % ('%d %d.%d' % x if x else '-', '%d %d.%d' % y if y else '-',
                                                  'lag %+d' % (y[0] - x[0]) if x and y and x[1:] == y[1:] else ''))
    print('draw events: PC %d, console %d' % (len(ep), len(ec)))
    i = j = 0
    shown = 0
    while i < len(ep) and j < len(ec) and shown < a.show:
        (fp, dp), (fc, dc) = ep[i], ec[j]
        tag = '' if dp == dc else '   <- draws differ'
        print('  PC f %6d (scene %2s) %5d draws | console f %6d %5d draws | lag %+d%s' % (fp, scene.get(fp), dp, fc, dc, fc - fp, tag))
        shown += 1
        i += 1
        j += 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('record')
    p.add_argument('--driver', required=True)
    p.add_argument('--out', required=True)
    p.add_argument('--name')
    p.add_argument('--frames', type=int, default=20000)
    p.add_argument('--movie', action='store_true', help='play the opening movie (needed to compare with the console)')
    p.add_argument('--card', help='a card folder copied into the run (driver load: the save to load)')
    p = sub.add_parser('replay')
    p.add_argument('replay')
    p.add_argument('--runs', type=int, default=2)
    p.add_argument('--name')
    p.add_argument('--paced', action='store_true', help='run paced at 60 retraces a second instead of unpaced (host timing check)')
    p = sub.add_parser('compare')
    p.add_argument('a')
    p.add_argument('b')
    p = sub.add_parser('console')
    p.add_argument('pc', help='the PC trace (.trace of record or replay)')
    p.add_argument('console', help='console.trace written by gb_dolphin.py')
    p.add_argument('--frames', type=int)
    p.add_argument('--show', type=int, default=60)
    p = sub.add_parser('invariants')
    p.add_argument('logs', nargs='+')
    p.add_argument('--iso')
    p.add_argument('--json')
    a = ap.parse_args()
    if a.cmd == 'record':
        cmd_record(a)
    elif a.cmd == 'replay':
        cmd_replay(a)
    elif a.cmd == 'console':
        cmd_console(a)
    elif a.cmd == 'compare':
        ta, tb = gb.load_trace(a.a), gb.load_trace(a.b)
        n, i = compare(ta, tb)
        print('compared %d frames; first difference: %s' % (n, 'none' if i is None else '%s vs %s' % (ta[i], tb[i])))
    elif a.cmd == 'invariants':
        import invariants
        invariants.main_cli(a)


if __name__ == '__main__':
    main()
