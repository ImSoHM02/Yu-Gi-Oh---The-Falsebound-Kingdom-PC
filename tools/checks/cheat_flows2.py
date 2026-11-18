#!/usr/bin/env python3
"""Real-game checks of cheats v2 (docs/cheats.md, "Cheats v2"), on top of the autoplay controller (autoplay.py, story_play.py,
story_run.py). The unit level is `--selftest` (port_selftest_cheats2.c); these flows play the game.

    python tools/checks/cheat_flows2.py battle --mode off|energy|dmg|exp   # mission 1's first battle with the v2 battle switches
    python tools/checks/cheat_flows2.py collection                         # give a monster, unlock marshals, add cards; save; load; win mission 1 at once
    python tools/checks/cheat_flows2.py clock                              # mission 1's map clock held, released, and on a condition's minute
    python tools/checks/cheat_flows2.py speed                              # a team's speed on mission 1's map at x1 and x4, never on blocked ground
    python tools/checks/cheat_flows2.py y15 --save <story run>/saves/m14   # Yugi's mission 15: the 08:30 march on JAKHUD with the clock frozen
    python tools/checks/cheat_flows2.py menushots                          # screenshots of the Cheats tab's v2 sections over mission 1's map
    python tools/checks/cheat_flows2.py all                                # everything above except y15

Environment: YUGIOH_EXE (the build to run), YUGIOH_DISC; --scratch (a folder for cards, settings and logs, emptied per flow). Every run is
unpaced (PORT_TURBO=1), muted, windowed on the second monitor (PORT_WINDOW_POS=2080,100), with its own card folder and settings file.
"""
import argparse
import os
import shutil
import sys

_here = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [_here, os.path.dirname(_here)]  # tools/checks and tools/ (autoplay, story_*)
from story_play import (MAKHAD, OUR_CASTLE, TARGET_BUTTON, boot_to_map, map_intro, march_and_fight,  # noqa: E402
                        order_from_base, popup_active)
import autoplay  # noqa: E402
import story_path  # noqa: E402
import story_run  # noqa: E402

SCRATCH = autoplay.scratch_dir('cheats2')


class Checks:
    def __init__(self):
        self.failed = 0
        self.passed = 0

    def check(self, ok, what):
        print('[check] %s: %s' % ('PASS' if ok else 'FAIL', what), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1


def fresh(path):
    shutil.rmtree(path, ignore_errors=True)
    os.makedirs(path, exist_ok=True)
    return path


def run(args, name, script, extra=(), card=None, keep_card=False):
    """One game process: own card folder (emptied unless keep_card), settings file and log under the scratch folder."""
    base = os.path.join(args.scratch, name)
    os.makedirs(base, exist_ok=True)
    card = card or os.path.join(base, 'card')
    if not keep_card:
        fresh(card)
    env = {'PORT_SETTINGS': os.path.join(base, 'yugioh_fk.ini'), 'PORT_CRASH_DIR': os.path.join(base, 'crash')}
    return autoplay.run(script, args=['--no-mods', '--frames', str(args.max_frames)] + list(extra), log_path=os.path.join(base, 'game.log'),
                        env_extra=env, card=card, movie='none')


def cheat(g, *ops):
    for op in ops:
        g.pending.append('CHEAT ' + op)


def cheat2(s):
    """The cheat2= field: switches, counters and whether win now is possible (port_autoplay.c)."""
    v = s.get('cheat2')
    if not v:
        return None
    p = v.split(',')
    names = ('freeze', 'speed', 'mine', 'enemy', 'energy', 'exp', 'energy_kept', 'exp_scaled', 'dmg_scaled', 'clock_held', 'clock_ran_on',
             'given', 'wins', 'winok')
    return {k: int(x) for k, x in zip(names, p)}


def own(s):
    m, k = (s.get('own') or '0,0').split(',')
    return int(m), int(k)


def owns(s, mid):
    """Monster `mid` is flagged owned (the ownbits= field)."""
    v = s.get('ownbits') or ''
    k = mid // 4
    return k < len(v) and (int(v[k], 16) >> (mid % 4)) & 1 == 1


def teams_xp(s):
    """{team: (marshal, monster, monster, monster)} experience from the xp= field."""
    out = {}
    v = s.get('xp')
    if v:
        for item in v.split(','):
            slot, ls = item.split(':')
            out[int(slot)] = tuple(int(x) for x in ls.split('/'))
    return out


def clock(s):
    return tuple(int(x) for x in (s.get('day') or '0,0,0,0').split(','))


# ---- battle: energy, damage, experience ------------------------------------------------------------------------------------------

BATTLE_MODES = {
    'off': ['on'],
    'energy': ['on', 'energy:1'],
    'dmg': ['on', 'dmg_mine:4', 'dmg_enemy:0'],
    'exp': ['on', 'exp_mult:4'],
}


def play_recorded_battle(g, rec, max_frames=40000):
    """The first battle with the plain attack: per frame the six hit points (bhp) and the six energies (ben)."""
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
            en = s.ints('ben')
            bat = s.ints('bat')
            if len(hp) == 6 and len(en) == 6:
                rec.append((hp, en))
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


def flow_battle(args, chk, mode):
    out = {}

    def script(g):
        boot_to_map(g)
        cheat(g, *BATTLE_MODES[mode])
        map_intro(g)
        out['xp0'] = teams_xp(g.state)
        order_from_base(g, OUR_CASTLE, MAKHAD, teams=(0, 1))
        march_and_fight(g, lambda s: s.scene == 3)
        rec = []
        s = play_recorded_battle(g, rec)
        g.wait(30)
        out['rec'] = rec
        out['xp1'] = teams_xp(g.state)
        out['c2'] = cheat2(g.state)
    run(args, 'battle_' + mode, script)
    rec = out['rec']
    chk.check(len(rec) > 100, '%s: the first battle was recorded (%d frames)' % (mode, len(rec)))
    own_en_drop = any(rec[i][1][k] < rec[i - 1][1][k] for i in range(1, len(rec)) for k in range(3))
    own_hp_drop = any(rec[i][0][k] < rec[i - 1][0][k] for i in range(1, len(rec)) for k in range(3) if rec[i][0][k] >= 0)
    steps = [rec[i - 1][0][k] - rec[i][0][k] for i in range(1, len(rec)) for k in range(3, 6) if rec[i][0][k] < rec[i - 1][0][k] and rec[i][0][k] > 0]
    gained = {t: tuple(b - a for a, b in zip(out['xp0'].get(t, (0, 0, 0, 0)), v)) for t, v in out['xp1'].items()}
    print('[flow] battle %s: own energy dropped %s, own hp dropped %s, enemy hit steps (not lethal) %s, experience gained %s, cheat2 %s'
          % (mode, own_en_drop, own_hp_drop, steps[:8], gained, out['c2']))
    out_path = os.path.join(args.scratch, 'battle_%s.txt' % mode)
    with open(out_path, 'w') as fh:
        fh.write('steps %s\ngained %s\nc2 %s\n' % (steps, gained, out['c2']))
    if mode == 'off':
        chk.check(own_en_drop, 'control: the player\'s monsters spend energy')
        chk.check(own_hp_drop, 'control: the player\'s monsters lose hit points')
    if mode == 'energy':
        chk.check(not own_en_drop, 'infinite energy: no frame where one of the player\'s monsters has less energy than the frame before')
        chk.check(out['c2'] and out['c2']['energy_kept'] > 0, 'infinite energy: energy losses were undone (%s)' % (out['c2'] and out['c2']['energy_kept']))
    if mode == 'dmg':
        chk.check(not own_hp_drop, 'enemy damage x0: the player\'s monsters never lose hit points to hits')
        chk.check(out['c2'] and out['c2']['dmg_scaled'] > 0, 'damage multipliers: hits were scaled (%s)' % (out['c2'] and out['c2']['dmg_scaled']))
    if mode == 'exp':
        chk.check(out['c2'] and out['c2']['exp_scaled'] > 0, 'experience x4: gains were multiplied (%s)' % (out['c2'] and out['c2']['exp_scaled']))
    return gained


def flow_battle_all(args, chk):
    """off, then the three switches; the experience of the exp run is compared with the control's (the same battle, same random numbers up
    to the first difference the multiplier makes)."""
    g_off = flow_battle(args, chk, 'off')
    flow_battle(args, chk, 'energy')
    flow_battle(args, chk, 'dmg')
    g_exp = flow_battle(args, chk, 'exp')
    off_total = sum(sum(v[1:]) for v in g_off.values())
    exp_total = sum(sum(v[1:]) for v in g_exp.values())
    m_off = sum(v[0] for v in g_off.values())
    m_exp = sum(v[0] for v in g_exp.values())
    print('[flow] experience after the first battle: monsters %d (x1) vs %d (x4), marshals %d vs %d' % (off_total, exp_total, m_off, m_exp))
    chk.check(off_total > 0 and exp_total >= 3 * off_total, 'experience x4: the monsters gained about four times as much (%d vs %d)' % (exp_total, off_total))
    chk.check(m_exp >= 3 * m_off and m_off > 0, 'experience x4: the marshals too (%d vs %d)' % (m_exp, m_off))


# ---- collection, save, load, win now ---------------------------------------------------------------------------------------------

GIVE_ID = 100   # a monster the first missions do not give


def flow_collection(args, chk):
    out = {}
    card = os.path.join(args.scratch, 'collection', 'card')
    fresh(card)

    def first(g):
        p = story_run.Player(g, story_run.Recorder(), 20000, print)
        story_run.boot_new_game(p, 0)
        s = p.s
        out['before'] = (own(s), int(s.get('cards', 0)), s.get('lv'))
        out['had'] = (owns(s, GIVE_ID), owns(s, 4))
        cheat(g, 'on', 'give_monster:%d:25' % GIVE_ID, 'unlock:all', 'give_card:27:5')
        p.hold('', 5)
        s = p.s
        out['after'] = (own(s), int(s.get('cards', 0)), s.get('lv'), cheat2(s))
        out['has_after'] = owns(s, GIVE_ID)
        cheat(g, 'give_monster:%d:40' % GIVE_ID)
        p.hold('', 3)
        out['again'] = (own(p.s), p.s.get('xp'))
        saved = story_run.save_at_world_menu(p)
        out['saved_gd'] = saved.get('gd')
        out['saved'] = (own(saved), int(saved.get('cards', 0)))
    run(args, 'collection', first, card=card, keep_card=True)

    def second(g):
        p = story_run.Player(g, story_run.Recorder(), 20000, print)
        loaded = story_run.load_from_title(p)
        out['loaded_gd'] = loaded.get('gd')
        s = p.s
        out['loaded'] = (own(s), int(s.get('cards', 0)), s.get('lv'))
        out['has_loaded'] = (owns(s, GIVE_ID), owns(s, 4))
        story_run.start_mission(p)
        map_intro(g)
        out['gold0'] = int(g.state.get('gold', 0))
        cheat(g, 'on')
        g.wait(2)
        g.wait_until(lambda s: (cheat2(s) or {}).get('winok') == 1, what='win now possible')
        out['day'] = g.state.get('day')
        cheat(g, 'win_now')
        s = march_and_fight(g, lambda s: s.scene == 1 and int(s.get('mission', 0)) >= 1, max_frames=40000)
        out['end'] = (int(s.get('mission')), int(s.get('gold')), own(s), int(s.get('cards', 0)), cheat2(s))
        out['has_end'] = (owns(s, GIVE_ID), owns(s, 4))
        out['frames_to_end'] = s.f
    run(args, 'collection_load', second, card=card, keep_card=True)
    print('[flow] collection', out)
    (m0, k0), c0, _ = out['before']
    (m1, k1), c1, _, c2 = out['after']
    chk.check(m1 >= m0 + 1, 'give_monster: one more monster owned (%d -> %d), and unlock all added the start teams\' monsters' % (m0, m1))
    chk.check(k1 > k0 and k1 >= 3, 'unlock all: more marshals unlocked (%d -> %d)' % (k0, k1))
    chk.check(c1 == c0 + 5, 'give_card: five cards more (%d -> %d)' % (c0, c1))
    chk.check(out['again'][0] == (m1, k1), 'giving an owned monster again changes nothing (%s)' % (out['again'][0],))
    chk.check(out['loaded_gd'] == out['saved_gd'], 'LOAD GAME gives back the saved GameData (CRC %s / %s)' % (out['loaded_gd'], out['saved_gd']))
    chk.check(out['loaded'][0] == out['saved'][0] and out['loaded'][1] == out['saved'][1], 'the loaded game has the cheated monsters, marshals and cards (%s)' % (out['loaded'][:2],))
    mission, gold, ownd, cards, c2e = out['end']
    chk.check(mission == 1, 'win now: mission 1 ended as won, the game moved on to mission 2 (mission %d)' % mission)
    chk.check(gold > out['gold0'], 'win now: the mission\'s reward gold was paid (%d -> %d)' % (out['gold0'], gold))
    chk.check(not out['had'][0] and out['has_after'] and out['has_loaded'][0] and out['has_end'][0],
              'give_monster: monster %d not owned before, owned after, after the load and after the mission (%s %s %s %s)'
              % (GIVE_ID, out['had'], out['has_after'], out['has_loaded'], out['has_end']))
    chk.check(out['has_end'][1], 'win now: Blackland Fire Dragon (0x04) is owned after the closing block (%s before it: %s)'
              % ('owned' if out['has_loaded'][1] else 'not owned', 'its opcode 59 guard skips the gift' if out['has_loaded'][1] else 'the block gave it'))
    print('[flow] owned monsters: %d before the mission, %d after it (the next mission\'s opening removes monsters it gives back later, '
          'opcode 36)' % (out['loaded'][0][0], ownd[0]))
    chk.check(cards >= out['loaded'][1], 'win now: reward cards added (%d -> %d)' % (out['loaded'][1], cards))
    chk.check(c2e is not None and c2e['wins'] == 1, 'win now: one win started (%s)' % c2e)


# ---- the map clock ---------------------------------------------------------------------------------------------------------------

def flow_clock(args, chk):
    out = {}

    def script(g):
        boot_to_map(g)
        map_intro(g)
        s0 = g.state
        out['start'] = clock(s0)
        cheat(g, 'on', 'freeze_clock:1')
        g.wait(2)
        a = clock(g.state)
        g.wait(900)
        b = clock(g.state)
        out['held'] = (a, b, g.state.get('left'), cheat2(g.state))
        cheat(g, 'freeze_clock:0')
        g.wait(300)
        out['released'] = clock(g.state)
        # midnight is a condition of y01 (if_midnight): freeze the clock at 23:59 and see it run through 00:00 to 00:01
        cheat(g, 'freeze_clock:1')
        g.wait(2)
        out['after_refreeze'] = clock(g.state)
    run(args, 'clock', script)
    print('[flow] clock', out)
    a, b, left, c2 = out['held']
    chk.check(a == b, 'freeze: the clock shows the same time 900 frames later (%s)' % (b,))
    chk.check(c2 and c2['clock_held'] >= 899, 'freeze: the tick held the clock (%s ticks)' % (c2 and c2['clock_held']))
    r = out['released']
    chk.check(r != b and (r[1] * 3600 + r[2] * 60 + r[3]) - (b[1] * 3600 + b[2] * 60 + b[3]) in range(500, 700),
              'released: the clock runs on, 2 game seconds a frame (%s -> %s)' % (b, r))


def flow_y15(args, chk):
    """Yugi's mission 15 (Y15) from a story run's start save: at 08:30 the script sends Yami Bakura's unit from base 2 to JAKHUD (base 1),
    and he takes it at 08:59:44 (the mission is lost). With the clock frozen from the start the 08:30 event never comes: Bakura stays,
    JAKHUD stays ours. Frozen again at 08:30 itself, the clock runs on to 08:31 (the event fires once, as without the cheat) and stops
    there; Bakura marches."""
    if not args.save:
        chk.check(False, 'y15 needs --save <story run>/saves/m14')
        return
    out = {}

    def make(mode):
        def script(g):
            p = story_run.Player(g, story_run.Recorder(), 40000, print)
            story_run.load_from_title(p)
            story_run.start_mission(p)
            map_intro(g)
            cheat(g, 'on', 'invincible:1')
            out[mode, 'start'] = clock(g.state)
            out[mode, 'u1_start'] = g.state.unit(1, 0)
            if mode == 'frozen':
                cheat(g, 'freeze_clock:1')
                g.wait(3000)
            else:
                # run until 08:30, then freeze
                g.wait_until(lambda s: clock(s)[1:3] >= (8, 30), max_frames=20000, what='08:30')
                out[mode, 'at'] = clock(g.state)
                cheat(g, 'freeze_clock:1')
                g.wait(200)
                out[mode, 'mid'] = clock(g.state)
                g.wait(800)
            s = g.state
            out[mode, 'end'] = clock(s)
            out[mode, 'u1_end'] = s.unit(1, 0)
            out[mode, 'owners'] = s.node_owners()
            out[mode, 'scene'] = s.scene
            out[mode, 'c2'] = cheat2(s)
        return script
    for mode in ('frozen', 'at830'):
        card = os.path.join(args.scratch, 'y15_' + mode, 'card')
        fresh(card)
        shutil.copytree(args.save, card, dirs_exist_ok=True)
        run(args, 'y15_' + mode, make(mode), card=card, keep_card=True)
    print('[flow] y15', out)
    st, en = out['frozen', 'start'], out['frozen', 'end']
    chk.check(st == en, 'Y15 frozen from the start: the clock stays at %s' % (st,))
    chk.check(out['frozen', 'owners'] and out['frozen', 'owners'][1] == 0, 'Y15 frozen: JAKHUD (base 1) is still the player\'s (owners %s)' % out['frozen', 'owners'])
    u0, u1 = out['frozen', 'u1_start'], out['frozen', 'u1_end']
    chk.check(u0 is not None and u1 is not None and abs(u0[1] - u1[1]) + abs(u0[2] - u1[2]) < 1.0,
              'Y15 frozen: Bakura\'s unit does not march (it waits for 08:30): %s -> %s' % (u0, u1))
    mid, end = out['at830', 'mid'], out['at830', 'end']
    chk.check(mid[1:3] == (8, 31) and mid[3] == 0 and end == mid, 'Y15 frozen at 08:30: the clock runs on to 08:31:00 and stops there (%s, %s)' % (mid, end))
    a0, a1 = out['at830', 'u1_start'], out['at830', 'u1_end']
    chk.check(a0 is not None and a1 is not None and abs(a0[1] - a1[1]) + abs(a0[2] - a1[2]) > 50,
              'Y15 frozen at 08:30: the 08:30 event fired once: Bakura marches (%s -> %s)' % (a0, a1))


# ---- the teams' speed ------------------------------------------------------------------------------------------------------------

def flow_speed(args, chk):
    res = {}

    def make(factor):
        def script(g):
            boot_to_map(g)
            map_intro(g)
            cheat(g, 'on', 'move_speed:%d' % factor)
            g.terrain = None
            g.pending.append('TERRAIN')
            g.step('')
            terr = story_path.Terrain(g.terrain) if g.terrain and g.terrain != 'none' else None
            order_from_base(g, OUR_CASTLE, MAKHAD, teams=(0,))
            path = []
            blocked = 0
            for _ in range(6000):
                s = g.state
                if s.scene != 6 or s.map_mode != 0:
                    break
                u = s.unit(0, 0)
                if u and (u[0] & 1):
                    path.append((s.f, u[1], u[2]))
                    if terr is not None:
                        c = story_path.Terrain.cell((u[1], u[2]))
                        if not terr.ok(*c):
                            blocked += 1
                g.step('A' if popup_active(s) and (s.f % 40) < 4 else '')
            res[factor] = (path, blocked, cheat2(g.state))
        return script
    for factor in (1, 4):
        run(args, 'speed_x%d' % factor, make(factor))
    v = {}
    for factor, (path, blocked, c2) in res.items():
        # the state line prints positions rounded to whole units: the speed is the straight distance of the first 100 frames of the walk
        # (the team walks straight at MAKHAD) over the frames it took
        n = min(len(path) - 1, 100)
        if n > 10:
            (f0, x0, z0), (f1, x1, z1) = path[0], path[n]
            v[factor] = ((x1 - x0) ** 2 + (z1 - z0) ** 2) ** 0.5 / (f1 - f0)
        else:
            v[factor] = 0.0
        print('[flow] speed x%d: %d frames on the map, %.3f units a frame over the first %d, frames on blocked ground %d, cheat2 %s'
              % (factor, len(path), v[factor], n, blocked, c2))
        chk.check(blocked == 0, 'speed x%d: the team never stands on blocked ground (terrain 0x63)' % factor)
    chk.check(v[1] > 0 and 3.6 < v[4] / v[1] < 4.4, 'speed x4: the team\'s step is four times as long (%.3f vs %.3f)' % (v[4], v[1]))


def flow_menushots(args, chk):
    """Screenshots of the Cheats tab over mission 1's map with the master switch on, scrolled down to the v2 sections (the menu script's
    frames are fixed: the map is up at the same frame in every unpaced run with the same inputs)."""
    shots = os.path.join(args.scratch, 'menushots')
    os.makedirs(shots, exist_ok=True)
    marks = [(7740, 0), (7760, 700), (7780, 1400), (7800, 2100), (7820, 2800)]
    ms = ['7720:open', '7720:tab=cheats'] + ['%d:scroll=%d' % (f, y) for f, y in marks] + ['7900:close']

    def script(g):
        boot_to_map(g)
        map_intro(g)
        chk.check(g.state.f < 7720, 'the map scene is up before the menu opens (frame %d)' % g.state.f)
        cheat(g, 'on', 'give_card:27:2', 'freeze_clock:1', 'move_speed:2', 'exp_mult:2')
        for f, y in marks:
            g.wait_until(lambda s, f=f: s.f >= f + 8, what='frame %d' % (f + 8))
            g.shot(os.path.join(shots, 'cheats_tab_%04d.png' % y))
            g.wait(2)
        g.wait_until(lambda s: s.f >= 7905, what='the menu closed')
    run(args, 'menushots', script, extra=['--menu-script', ','.join(ms)])
    n = len([x for x in os.listdir(shots) if x.endswith('.png')])
    chk.check(n == len(marks), 'menu screenshots written (%d) in %s' % (n, shots))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('flow', choices=['battle', 'collection', 'clock', 'speed', 'y15', 'menushots', 'all'])
    ap.add_argument('--mode', default='all', choices=['all', 'off', 'energy', 'dmg', 'exp'])
    ap.add_argument('--scratch', default=os.environ.get('YUGIOH_SCRATCH', SCRATCH))
    ap.add_argument('--save', default='', help='y15: the card folder of a story run\'s start save of mission 15 (<out>/saves/m14)')
    ap.add_argument('--max-frames', type=int, default=200000)
    args = ap.parse_args()
    os.makedirs(args.scratch, exist_ok=True)
    chk = Checks()
    flows = [args.flow] if args.flow != 'all' else ['battle', 'collection', 'clock', 'speed']
    for f in flows:
        if f == 'battle':
            if args.mode == 'all':
                flow_battle_all(args, chk)
            else:
                flow_battle(args, chk, args.mode)
        elif f == 'collection':
            flow_collection(args, chk)
        elif f == 'clock':
            flow_clock(args, chk)
        elif f == 'speed':
            flow_speed(args, chk)
        elif f == 'y15':
            flow_y15(args, chk)
        elif f == 'menushots':
            flow_menushots(args, chk)
    print('[flow] %d passed, %d failed' % (chk.passed, chk.failed))
    return 1 if chk.failed else 0


if __name__ == '__main__':
    sys.exit(main())
