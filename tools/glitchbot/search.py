#!/usr/bin/env python3
"""Frame-offset searches (port/docs/glitchbot.md, "Searches"): only the wait before one action changes; the outcome is predicted for every
offset from the HSD_Rand state (tools/rng_predict.py, gb_sim.py) and a sample of offsets is played in the game to confirm it.

    search.py newgame [--hero 0] [--predict 900] [--sample 0-59] [--jobs 3]
        the wait D (frames) at the hero select before A: the start rosters rolled by game_data_init a fixed number of frames later
    search.py enemy --mission y03 [--predict 900] [--sample 0-29] [--jobs 3]
        the wait D at the world map menu before START: the enemy army rolled by mission_setup_enemy (--start-mission builds the save)
    search.py battle --mission y01 --action attack|flee [--sample 0-39] [--jobs 3]
        the wait D in the first battle's first command menu before A (attack, then A on the first enemy) or L (flee): crit, damage, flee

Each sample is one fresh process (about 2 to 20 s unpaced); results go to <work>/search/<kind>_<mission>.json and a table on stdout.
"""
import argparse
import concurrent.futures as cf
import json
import os
import sys
import time

import gb_common as gb
import gb_sim

sys.path.insert(0, os.path.join(gb.HERE, '..'))
sys.path.insert(0, os.path.join(gb.ROOT, 'tools'))
import rng_predict as rp  # noqa: E402
import story_play as sp  # noqa: E402

STORY_OF = {'y': 0, 's': 1, 'j': 2}


def ranges(spec):
    out = []
    for part in spec.split(','):
        if '-' in part:
            a, b = part.split('-')
            out.extend(range(int(a), int(b) + 1))
        elif part:
            out.append(int(part))
    return out


def dist(a, b, limit=40000):
    s = a
    for n in range(limit + 1):
        if s == b:
            return n
        s = rp.step(s)
    return None


class Watch:
    """Follows the RNG from frame to frame: the first frame (after `after`) whose step count exceeds its retraces by >= min_draws."""

    def __init__(self, g):
        self.g = g
        self.prev = gb.rng_of(g.state)
        self.prev_f = g.state.f
        self.events = []

    def step(self, pad=''):
        s = self.g.step(pad)
        if s is None:
            return s
        r, t = gb.rng_of(s)
        n = dist(self.prev[0], r, 20000)
        draws = None if n is None else n - (t - self.prev[1])
        if draws:
            self.events.append((self.prev_f, self.prev[0], draws, s.scene))   # (frame whose logic drew, state at its line, draws)
        self.prev = (r, t)
        self.prev_f = s.f
        return s

    def hold(self, pad, n):
        for _ in range(n):
            s = self.step(pad)
        return self.g.state

    def until(self, cond, pad='', every=0, hold=4, max_frames=40000, what=''):
        k = 0
        while not cond(self.g.state):
            p = pad if not every or (k % every) < hold else ''
            if self.step(p) is None:
                raise RuntimeError('game ended waiting for ' + what)
            k += 1
            if k > max_frames:
                raise TimeoutError('gave up waiting for %s at f %d' % (what, self.g.state.f))
        return self.g.state


def parse_roster(text, key):
    out = {}
    for tok in (text or '').split():
        if tok.startswith(key + '='):
            for e in tok[len(key) + 1:].split(','):
                i, lv, hp, a, d = map(int, e.split(':'))
                out[i] = {'id': i, 'level': lv, 'hp': hp, 'atk': a, 'def': d}
    return out


def total(stats, ids=None):
    return sum(v['hp'] + v['atk'] + v['def'] for k, v in stats.items() if ids is None or k in ids)


# ---- NEW GAME ---------------------------------------------------------------------------------------------------------------

def newgame_sample(d, hero, tag):
    g = gb.start('s_ng_%s_%03d' % (tag, d))
    try:
        w = Watch(g)
        w.until(lambda s: s.f >= 400, what='the title')
        for pad, n in (('START', 4), ('', 76), ('A', 4), ('', 76), ('A', 4), ('', 136)):
            w.hold(pad, n)
        w.until(lambda s: s.get('title', '').split(',')[0] == '14', what='the hero select')
        h = g.state.f
        h_rng = gb.rng_of(g.state)[0]
        for _ in range(hero):
            w.hold('RIGHT', 4)
            w.hold('', 20)
        w.events.clear()
        w.hold('', d)
        a_frame = g.state.f
        w.hold('A', 4)
        w.until(lambda s: any(e[2] >= 1000 for e in w.events), max_frames=600, what='the NEW GAME draws')
        ev = [e for e in w.events if e[2] >= 1000][0]
        g.pending.append('ROSTER')
        g.step('')
        return {'d': d, 'hero_select_f': h, 'hero_select_rng': '%08x' % h_rng, 'a_frame': a_frame, 'draw_frame': ev[0],
                'pre_state': '%08x' % ev[1], 'draws': ev[2], 'g0': parse_roster(g.roster, 'g0')}
    finally:
        g.quit()


def story_team_ids(t, story):
    """{team: [monster ids]} of the story's start units 1..9 that are above level 1 (team 0 is the hero's own, level 1 or 3)."""
    return {n: [mid for lv, mid in u['monsters'] if mid < gb_sim.MONSTER_COUNT]
            for n, u in enumerate(t.start_units[story]) if u['marshal'] < gb_sim.MARSHAL_COUNT}


def cmd_newgame(a):
    t = gb_sim.Tables(gb.default_iso())
    story = a.hero
    teams = story_team_ids(t, story)
    ref = newgame_sample(0, a.hero, 'ref')
    lag = ref['draw_frame'] - ref['a_frame']          # frames from the first A frame to the frame whose logic draws
    base_f = ref['hero_select_f']
    base = int(ref['hero_select_rng'], 16)
    hero_wait = 24 * a.hero                            # the RIGHT presses before the wait

    def predict(d):
        a_frame = base_f + hero_wait + d
        pre = rp.jump(base, 2 * (a_frame + lag - base_f))
        sim, n = gb_sim.new_game(t, pre)
        return pre, sim, n
    rows = []
    for d in range(a.predict + 1):
        pre, sim, n = predict(d)
        row = {'d': d, 'pre': '%08x' % pre, 'all': total({k: v for k, v in sim.items() if any(k in ids for tm, ids in teams.items() if tm)})}
        for tm, ids in teams.items():
            row['t%d' % tm] = total(sim, ids)
        rows.append(row)
    samples = []
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for res in ex.map(lambda d: newgame_sample(d, a.hero, 'h%d' % a.hero), ranges(a.sample)):
            pre, sim, n = predict(res['d'])
            got = res['g0']
            ok_state = res['pre_state'] == '%08x' % pre
            mism = [k for k, v in sim.items() if v['level'] > 1 and got.get(k) != v]
            res.update({'predicted_pre': '%08x' % pre, 'state_ok': ok_state, 'stats_ok': not mism, 'mismatch': mism[:5]})
            res.pop('g0')
            samples.append(res)
            print('sample D=%3d A at f %d, draws at f %d (%d), state %s, stats %s' % (res['d'], res['a_frame'], res['draw_frame'], res['draws'],
                  'ok' if ok_state else 'DIFF %s vs %s' % (res['pre_state'], res['predicted_pre']), 'ok' if not mism else 'DIFF %s' % mism[:5]),
                  flush=True)
    report(a, 'newgame_h%d' % a.hero, rows, samples, teams, {'lag': lag, 'hero_select_f': base_f, 'hero_select_rng': ref['hero_select_rng']},
           higher_better=True)


# ---- the enemy army at START ---------------------------------------------------------------------------------------------------

def enemy_sample(mission, d):
    g = gb.start('s_en_%s_%03d' % (mission, d), ['--start-mission', mission])
    try:
        w = Watch(g)
        w.until(lambda s: s.scene == 1, 'A', every=30, what='the Team Make Up menu')
        w.hold('', 60)
        w.until(sp_at_world_menu, 'B', every=60, max_frames=3000, what='the world map menu')
        w.hold('', 200)
        m0 = g.state.f
        m0_rng = gb.rng_of(g.state)[0]
        w.events.clear()
        w.hold('', d)
        a_frame = g.state.f
        w.hold('START', 4)
        w.until(lambda s: bool(w.events) or s.scene == 6, max_frames=400, what='the START draws')
        ev = w.events[0] if w.events else None
        g.pending.append('ROSTER')
        g.step('')
        return {'d': d, 'menu_f': m0, 'menu_rng': '%08x' % m0_rng, 'a_frame': a_frame, 'draw_frame': ev[0] if ev else None,
                'pre_state': '%08x' % ev[1] if ev else None, 'draws': ev[2] if ev else 0, 'g1': parse_roster(g.roster, 'g1'),
                'story': int(g.state.get('story', 0)), 'mission': int(g.state.get('mission', 0))}
    finally:
        g.quit()


def sp_at_world_menu(s):
    return s.scene == 5 and s.get('hub', '').startswith('0,')


def cmd_enemy(a):
    t = gb_sim.Tables(gb.default_iso())
    story = STORY_OF[a.mission[0].lower()]
    mission = int(a.mission[1:]) - 1
    ref = enemy_sample(a.mission, 0)
    lag = ref['draw_frame'] - ref['a_frame']
    base_f, base = ref['menu_f'], int(ref['menu_rng'], 16)
    units = [u for u in t.missions[story][mission] if u['marshal'] < gb_sim.MARSHAL_COUNT]
    teams = {n: [mid for lv, mid in u['monsters'] if mid < gb_sim.MONSTER_COUNT] for n, u in enumerate(units)}

    def predict(d):
        pre = rp.jump(base, 2 * (base_f + d + lag - base_f))
        sim, n = gb_sim.enemy_army(t, pre, story, mission)
        return pre, sim, n
    rows = []
    for d in range(a.predict + 1):
        pre, sim, n = predict(d)
        row = {'d': d, 'pre': '%08x' % pre, 'all': total(sim), 'draws': n}
        for tm, ids in teams.items():
            row['t%d' % tm] = total(sim, ids)
        rows.append(row)
    samples = []
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for res in ex.map(lambda d: enemy_sample(a.mission, d), ranges(a.sample)):
            pre, sim, n = predict(res['d'])
            got = res.pop('g1')
            mism = [k for k, v in sim.items() if v['level'] > 1 and got.get(k) != v]
            res.update({'predicted_pre': '%08x' % pre, 'state_ok': res['pre_state'] == '%08x' % pre, 'stats_ok': not mism,
                        'draws_ok': res['draws'] == n, 'mismatch': mism[:5]})
            samples.append(res)
            print('sample D=%3d START at f %d, draws at f %s (%d, sim %d), state %s, stats %s' % (
                res['d'], res['a_frame'], res['draw_frame'], res['draws'], n, 'ok' if res['state_ok'] else 'DIFF',
                'ok' if not mism else 'DIFF %s' % mism[:5]), flush=True)
    report(a, 'enemy_%s' % a.mission, rows, samples, teams, {'lag': lag, 'menu_f': base_f, 'menu_rng': ref['menu_rng']}, higher_better=False)


def report(a, name, rows, samples, teams, ref, higher_better):
    out_dir = os.path.join(gb.DEFAULT_WORK, 'search')
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, name + '.json')
    json.dump({'ref': ref, 'teams': teams, 'rows': rows, 'samples': samples}, open(path, 'w'), indent=1)
    vals = [r['all'] for r in rows]
    mean = sum(vals) / len(vals)
    order = sorted(rows, key=lambda r: -r['all'] if higher_better else r['all'])
    print('%s: %d offsets predicted, %d played: state %d/%d, stats %d/%d confirmed' % (
        name, len(rows), len(samples), sum(s['state_ok'] for s in samples), len(samples), sum(s['stats_ok'] for s in samples), len(samples)))
    print('total ATK+DEF+HP of the rolled teams: mean %.0f, min %d, max %d' % (mean, min(vals), max(vals)))
    print('best offsets: %s' % ', '.join('D=%d %d (%+.0f)' % (r['d'], r['all'], r['all'] - mean) for r in order[:8]))
    for tm in sorted(teams):
        tv = [r['t%d' % tm] for r in rows]
        if max(tv) == min(tv):
            continue
        b = (max if higher_better else min)(rows, key=lambda r: r['t%d' % tm])
        print('  team %d (%s): mean %.0f, range %d..%d (%.1f%%), best D=%d' % (tm, '/'.join(str(i) for i in teams[tm]), sum(tv) / len(tv),
              min(tv), max(tv), 100.0 * (max(tv) - min(tv)) / (sum(tv) / len(tv)), b['d']))
    for w in (30, 90, 300):
        sub = rows[:w + 1]
        b = (max if higher_better else min)(sub, key=lambda r: r['all'])
        print('  best within %3d frames: D=%d %d (%+.0f against the mean)' % (w, b['d'], b['all'], b['all'] - mean))
    print('written', path)


# ---- the first battle -------------------------------------------------------------------------------------------------------

def battle_sample(mission, action, d):
    g = gb.start('s_bt_%s_%s_%03d' % (mission, action, d), ['--start-mission', mission])
    try:
        w = Watch(g)
        w.until(lambda s: s.scene == 1, 'A', every=30, what='the Team Make Up menu')
        sp.team_menu_to_map(g)
        sp.map_intro(g)
        sp.order_from_base(g, sp.OUR_CASTLE, sp.MAKHAD, teams=(0,))
        n = 0
        while g.state.scene != 3:
            s = g.state
            pad = 'A' if (n % 40) < 4 and (s.scene in (5, -2, 1) or (s.scene == 6 and (s.map_mode in (3, 9, 4) or sp.popup_active(s)))) else ''
            g.step(pad)
            n += 1
            if n > 30000:
                raise TimeoutError('no battle')
        w = Watch(g)
        # the first command menu of one of our monsters
        w.until(lambda s: bool(s.ints('bat')) and s.ints('bat')[0] == 5 and s.ints('bat')[3] < 3, 'A', every=40, max_frames=3000,
                what='a command menu')
        w.hold('', 8)   # the A of the intro released
        s = g.state
        c_f, c_rng = s.f, gb.rng_of(s)[0]
        acting = s.ints('bat')[3]
        hp0 = s.ints('bhp')
        en0 = s.ints('ben')
        w.events.clear()
        w.hold('', d)
        a_frame = g.state.f
        a_rng = gb.rng_of(g.state)[0]
        res = {'d': d, 'menu_f': c_f, 'menu_rng': '%08x' % c_rng, 'a_frame': a_frame, 'a_rng': '%08x' % a_rng, 'acting': acting,
               'hp0': hp0, 'energy': en0, 'bid': s.get('bid')}
        if action == 'flee':
            w.hold('L', 4)
            trace = []
            for _ in range(400):
                s = g.state
                bat = s.ints('bat')
                trace.append((s.f, bat[0] if bat else -1, bat[4] if bat else -1, s.get('rng').split(',')[0], s.scene))
                if s.scene != 3 or (bat and bat[0] == 5 and s.f > a_frame + 30):
                    break
                w.step('')
            res['fled'] = g.state.scene != 3 or (g.state.ints('bat') and g.state.ints('bat')[0] != 5)
            res['chance'] = max((x[2] for x in trace if x[1] in (0x71, 0x72, 0x73, 0x74)), default=None)
            res['phases'] = trace[:16]
            res['draw_events'] = w.events[:6]
        else:
            w.hold('A', 4)
            # target selection (phase 0x16): A on the first living enemy
            k = 0
            hit = None
            for _ in range(900):
                s = g.state
                bat = s.ints('bat')
                hp = s.ints('bhp')
                if s.scene != 3:
                    break
                pad = ''
                if bat and bat[0] in (0x15, 0x16) and len(hp) == 6:
                    base = 3 if bat[0] == 0x16 else 0
                    alive = [i for i in range(3) if hp[base + i] > 0] or [0]
                    if (k % 40) < 4:
                        pad = sp.TARGET_BUTTON[alive[0]]
                    res.setdefault('target', alive[0])
                k += 1
                w.step(pad)
                hp = g.state.ints('bhp')
                if hit is None and len(hp) == 6 and len(hp0) == 6 and any(hp[3 + i] < hp0[3 + i] for i in range(3)):
                    hit = (g.state.f, [hp0[3 + i] - hp[3 + i] for i in range(3)])
                    break
            res['hit'] = hit
            res['damage'] = max(hit[1]) if hit else 0
            res['draw_events'] = [(e[0], '%08x' % e[1], e[2]) for e in w.events[:12]]
        return res
    finally:
        g.quit()


def cmd_battle(a):
    samples = []
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for res in ex.map(lambda d: battle_sample(a.mission, a.action, d), ranges(a.sample)):
            samples.append(res)
            if a.action == 'flee':
                print('D=%3d L at f %d chance %s fled %s' % (res['d'], res['a_frame'], res['chance'], res['fled']), flush=True)
            else:
                print('D=%3d A at f %d hit %s damage %d' % (res['d'], res['a_frame'], res['hit'], res['damage']), flush=True)
    samples.sort(key=lambda r: r['d'])
    summary = attack_analysis(samples, a.predict) if a.action == 'attack' and samples else None
    out_dir = os.path.join(gb.DEFAULT_WORK, 'search')
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, 'battle_%s_%s.json' % (a.mission, a.action))
    json.dump({'samples': samples, 'summary': summary}, open(path, 'w'), indent=1)
    print('written', path)


def tdiv(a, b):
    """C integer division (truncation toward zero)."""
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b > 0) else -q


def attack_analysis(samples, predict):
    """The first attack's rolls (battle_target_dodges, then battle_fx_attack_basic: critical, damage factor) predicted per offset D from the
    D = 0 sample's states, checked against every sample: the states (a wait draws nothing), the critical (damage about doubled), and the
    damage, fitted as trunc(P * j / 10000) + c with the predicted factor j (P = the attack's power, c = (P - DEF) / 10)."""
    t = gb_sim.Tables(gb.default_iso())
    r0 = samples[0]
    d0 = r0['d']
    ev = [(f, int(st, 16), n) for f, st, n in r0['draw_events']]
    hitf = r0['hit'][0] if r0['hit'] else None
    crit_ev = [e for e in ev if e[2] >= 2 and (hitf is None or e[0] < hitf)][-1]
    dodge_ev = [e for e in ev if e[0] < crit_ev[0] and e[2] == 1]
    dodge_ev = dodge_ev[-1] if dodge_ev else None
    ids = [int(x.split(':')[0]) for x in r0['bid'].split(',')]
    att = ids[r0['acting']]
    tgt = ids[3 + r0.get('target', 0)]
    luck_a, luck_t = min(t.defs[att]['luck'], 99), min(t.defs[tgt]['luck'], 99)

    def pred(d):
        pc = rp.jump(crit_ev[1], (2 * (d - d0)) % 2 ** 32)
        crit = (luck_a * 10) // 2 > rp.roll(1000, rp.value(pc))
        j = rp.roll(201, rp.value(rp.step(pc))) - 100
        hit = True
        if dodge_ev:
            hit = (luck_t * 10) // 2 <= rp.roll(1000, rp.value(rp.jump(dodge_ev[1], (2 * (d - d0)) % 2 ** 32)))
        return {'d': d, 'pre_crit': '%08x' % pc, 'crit': crit, 'j': j, 'hit': hit}
    checks = []
    for r in samples:
        p = pred(r['d'])
        evs = [(f, st, n) for f, st, n in r['draw_events'] if n >= 2]
        seen = [st for f, st, n in evs if f == crit_ev[0] + (r['d'] - d0)]
        checks.append({'d': r['d'], 'state_ok': bool(seen) and seen[0] == p['pre_crit'], 'crit': p['crit'], 'j': p['j'], 'hit': p['hit'],
                       'damage': r['damage']})
    plain = [c for c in checks if not c['crit'] and c['hit']]
    # damage = trunc(P * j / 10000) + P / 10 (battle_fx_attack_basic with an unguarded target), a critical doubles P
    fit = None
    for P in range(1, 30000):
        if all(c['damage'] == tdiv(P * c['j'], 10000) + P // 10 for c in plain):
            fit = (P, P // 10)
            break
    crit_ok = None
    if fit:
        P = fit[0]
        crit_ok = all(x['damage'] == tdiv(2 * P * x['j'], 10000) + (2 * P) // 10 for x in checks if x['crit'] and x['hit'])
    miss_ok = all(x['damage'] == 0 for x in checks if not x['hit'])
    table = [pred(d) for d in range(predict + 1)]
    crit_frames = [x['d'] for x in table if x['crit'] and x['hit']]
    print('first attack: attacker %d (luck %d: critical %.1f%%), target %d (luck %d: dodge %.1f%%); rolls on frame %d (+D), dodge roll frame %s' % (
        att, luck_a, luck_a * 0.5, tgt, luck_t, luck_t * 0.5, crit_ev[0] - d0, dodge_ev[0] - d0 if dodge_ev else None))
    print('samples: states %d/%d as predicted (hits); misses %s (%s); damage of every plain hit = trunc(P j / 10000) + P / 10 with P = %s; '
          'criticals %s (damage %s)' % (
              sum(c['state_ok'] for c in checks if c['hit']), sum(1 for c in checks if c['hit']), [c['d'] for c in checks if not c['hit']],
              'no damage, as predicted' if miss_ok else 'DAMAGE', fit[0] if fit else 'no fit', [c['d'] for c in checks if c['crit']],
              'as predicted' if crit_ok else crit_ok))
    print('critical hits for D = 0..%d: %d offsets: %s' % (predict, len(crit_frames), crit_frames[:40]))
    best = max(table[:91], key=lambda x: (x['hit'] and x['crit'], x['j']))
    print('best within 90 frames: D=%d (critical %s, factor %+d)' % (best['d'], best['crit'], best['j']))
    return {'attacker': att, 'target': tgt, 'luck': [luck_a, luck_t], 'fit': fit, 'checks': checks, 'crit_offsets': crit_frames,
            'crit_damage_ok': crit_ok, 'miss_ok': miss_ok}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('newgame')
    p.add_argument('--hero', type=int, default=0)
    p.add_argument('--predict', type=int, default=900)
    p.add_argument('--sample', default='0-29')
    p.add_argument('--jobs', type=int, default=3)
    p = sub.add_parser('enemy')
    p.add_argument('--mission', required=True)
    p.add_argument('--predict', type=int, default=900)
    p.add_argument('--sample', default='0-29')
    p.add_argument('--jobs', type=int, default=3)
    p = sub.add_parser('battle')
    p.add_argument('--mission', default='y01')
    p.add_argument('--action', choices=('attack', 'flee'), default='attack')
    p.add_argument('--sample', default='0-39')
    p.add_argument('--predict', type=int, default=900)
    p.add_argument('--jobs', type=int, default=3)
    a = ap.parse_args()
    t0 = time.time()
    {'newgame': cmd_newgame, 'enemy': cmd_enemy, 'battle': cmd_battle}[a.cmd](a)
    print('%.0f s' % (time.time() - t0))


if __name__ == '__main__':
    main()
