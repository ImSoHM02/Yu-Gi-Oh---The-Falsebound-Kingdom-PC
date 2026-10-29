#!/usr/bin/env python3
"""Invariant checker over the state lines of --autoplay logs (port/docs/glitchbot.md, "Invariants").

    invariants.py LOG [LOG ...] [--iso ISO] [--json out.json]

Each LOG is the log of one process (autoplay.Game writes every "@S" line and the game's other output into it); several logs of one story
run are given in their order (story_run.py's logs/s<story>_m<NN>.log), so that a save at the end of one process can be compared with the
load at the start of the next. Every check is a rule read from the game code; a failure names the rule, the frame, the values, and
the lines around it.

    gold      MapScene.gold (mgold=) changes only by: +573 (the button code, map.c:2753), a base's prize when a base becomes the
              player's (map_base_event, map.c:5417), the mission reward of opcode 39 (map.c:1920, its window is popup 0), a purchase in the
              base menu (map mode 2: facilities map.c:8362, refills, shop, healing map.c:8374-8387). GameData.gold (gold=) changes only:
              to the map's gold when a map ends (map.c:1237), to 1000 at NEW GAME (card_data.c:1669), by a LOAD GAME (save windows),
              or by a cheat op (the log's "[autoplay] cheat" lines).
    wall      no active unit (MapUnit.flags bit 0, not bit 4) has its centre in a terrain cell 0x63 (move_blocked, map.c:9627); the
              grids are read from the disc (mapNNN_map_NNN.dat, 90 x 90 at +0x8164, as map_terrain_at reads them).
    arena     every battle starts with MapScene.battle_arena (arena=) in 0..19 (arena_def_get returns NULL above, handbook 7.4 #12).
    clock     the map clock (day=) moves only while the map scene is in play: map mode not 3, 4, 9 or 0x3E7, MapScene.flags bit 0 clear,
              not paused (map_clock_tick, map.c:1287); a step back (opcode 19) is reported as a note.
    voices    the AX voices running and acquired (snd=) stay at 64 or fewer.
    load      the GameData CRC (gd=) after a LOAD GAME equals the CRC after the last save of the previous log.
    mission   `mission` goes up by exactly one per won map (map_update, bit 29) and changes otherwise only at NEW GAME, a load or a
              mission select; it never goes down outside those.
"""
import json
import os
import re
import struct
import sys

MAP_PLAY_EXCLUDED = (3, 4, 9, 0x3E7)


class Line:
    __slots__ = ('f', 'kv', 'raw')

    def __init__(self, raw):
        self.raw = raw
        self.kv = dict(t.split('=', 1) for t in raw.split()[1:] if '=' in t)
        self.f = int(self.kv.get('f', -1))

    def get(self, k, d=None):
        return self.kv.get(k, d)

    def i(self, k, d=-1):
        v = self.kv.get(k)
        try:
            return int(v)
        except (TypeError, ValueError):
            return d

    def ints(self, k):
        v = self.kv.get(k)
        if not v:
            return []
        return [int(x) for x in re.split(r'[,./:]', v) if re.fullmatch(r'-?\d+', x)]

    @property
    def scene(self):
        return self.i('scene')


def read_log(path):
    """[(Line, [other lines printed before it])] in order."""
    out = []
    extra = []
    for raw in open(path, encoding='utf-8', errors='replace'):
        if raw.startswith('@S '):
            out.append((Line(raw.strip()), extra))
            extra = []
        else:
            extra.append(raw.rstrip())
    return out


# ---- terrain from the disc ------------------------------------------------------------------------------------------------

def fst(f):
    f.seek(0x424)
    off, size = struct.unpack('>II', f.read(8))
    f.seek(off)
    data = f.read(size)
    n = struct.unpack('>I', data[8:12])[0]
    strtab = data[n * 12:]
    files, path, ends = {}, [], []
    for i in range(1, n):
        w0, a, b = struct.unpack('>III', data[i * 12:i * 12 + 12])
        while ends and i >= ends[-1]:
            ends.pop()
            path.pop()
        name = strtab[w0 & 0xFFFFFF:].split(b'\0', 1)[0].decode('ascii', 'replace')
        if w0 >> 24:
            path.append(name)
            ends.append(b)
        else:
            files[name.lower()] = (a, b)
    return files


class Terrain:
    def __init__(self, iso):
        self.iso = iso
        self.cache = {}
        self.files = None
        if iso:
            with open(iso, 'rb') as f:
                self.files = fst(f)

    def grid(self, stage):
        if self.files is None:
            return None
        if stage not in self.cache:
            name = 'map%03d_map_%03d.dat' % (stage, stage)
            g = None
            if name in self.files:
                a, b = self.files[name]
                with open(self.iso, 'rb') as f:
                    f.seek(a + 0x8164)
                    g = f.read(8100)
            self.cache[stage] = g
        return self.cache[stage]

    @staticmethod
    def cell(x, z):
        gx, gz = int((x + 1440.0) // 32), int((z + 1440.0) // 32)
        return gx, gz


# ---- the checks -------------------------------------------------------------------------------------------------------------

class Checker:
    def __init__(self, terrain):
        self.t = terrain
        self.hits = []
        self.notes = []
        self.counts = {}
        self.last_save_gd = None

    def hit(self, rule, log, line, msg):
        self.hits.append({'rule': rule, 'log': os.path.basename(log), 'f': line.f, 'msg': msg})

    def note(self, rule, log, line, msg):
        self.notes.append({'rule': rule, 'log': os.path.basename(log), 'f': line.f, 'msg': msg})

    def count(self, k):
        self.counts[k] = self.counts.get(k, 0) + 1

    def run(self, path, rows=None):
        rows = read_log(path) if rows is None else rows
        if not rows:
            return
        first_load_gd = None
        saw_title_load = False
        last_save_gd = None
        cheat_frames = set()
        map_won = False          # a mission increment has been seen for the current map session
        last_map_f = -10 ** 9
        recent_capture = -10 ** 9
        recent_reward = -10 ** 9
        recent_save = -10 ** 9   # the save windows were up (a load or a save)
        prev = None
        last_title_f = -10 ** 9
        hero_select = False
        battle_entry_checked = False
        for idx, (s, extra) in enumerate(rows):
            if any('[autoplay] cheat' in e for e in extra):
                cheat_frames.add(s.f)
            sc = s.scene
            if sc == 8:
                last_title_f = s.f
                if s.get('title', '').split(',')[0] == '14':
                    hero_select = True     # NEW GAME (or a finished story's hero select): not a plain load
            if s.get('save', '0,').split(',')[0] not in ('0', None):
                recent_save = s.f
            self.count('frames')
            # voices
            snd = s.ints('snd')
            if snd:
                self.count('voice frames')
                if snd[0] > 64 or (len(snd) > 1 and snd[1] > 64):
                    self.hit('voices', path, s, 'snd=%s: more than 64 voices' % s.get('snd'))
            if sc == 6:
                last_map_f = s.f
                own = s.ints('nodeown')
                pop = s.get('popup', '0,0').split(',')
                if pop and pop[0] not in ('0', ''):
                    recent_reward = s.f
                if prev is not None and prev.scene == 6:
                    pown = prev.ints('nodeown')
                    if len(own) == len(pown) and any(a == 0 and b != 0 for a, b in zip(own, pown)):
                        recent_capture = s.f
                self.check_wall(path, s)
            # battle entry: the arena of the last map line before the battle scene
            if sc == 3 and not battle_entry_checked:
                battle_entry_checked = True
                m = self.last_map_line
                if m is not None:
                    self.count('battles')
                    a = m.i('arena')
                    if not (0 <= a <= 19):
                        self.hit('arena', path, s, 'battle started with arena=%s (map line f=%d)' % (m.get('arena'), m.f))
            if sc == 6:
                battle_entry_checked = False
                self.last_map_line = s
            if prev is not None:
                self.check_gold(path, prev, s, cheat_frames, recent_capture, recent_reward, recent_save)
                self.check_clock(path, prev, s, cheat_frames)
                # mission
                pm, m = prev.i('mission'), s.i('mission')
                if pm != m:
                    self.count('mission changes')
                    near_map = s.f - last_map_f < 600
                    title = sc == 8 or prev.scene == 8 or s.f - last_title_f < 300   # NEW GAME or LOAD GAME from the title
                    if m == pm + 1 and near_map and not map_won:
                        map_won = True
                    elif title or s.f < 2000:
                        pass
                    else:
                        self.hit('mission', path, s, 'mission %d -> %d (scene %d, %d frames after the map)' % (pm, m, sc, s.f - last_map_f))
                if sc == 6 and prev.scene != 6:
                    map_won = False
                # load: the first frame after the title once a LOAD GAME was made (save windows seen in the title scene)
                if prev.scene == 8 and sc != 8 and recent_save > 0 and first_load_gd is None and not hero_select:
                    first_load_gd = (s.get('gd'), s)
                # save: the save windows close in the hub
                if sc == 5 and prev.get('save', '0,').split(',')[0] != '0' and s.get('save', '0,').split(',')[0] == '0':
                    last_save_gd = s.get('gd')
            prev = s
        if first_load_gd is not None:
            self.count('loads')
            if self.last_save_gd is not None:
                if first_load_gd[0] != self.last_save_gd:
                    self.hit('load', path, first_load_gd[1], 'gd=%s after the load, %s after the save of the previous log' % (first_load_gd[0], self.last_save_gd))
                else:
                    self.count('loads checked')
        self.last_save_gd = last_save_gd

    last_map_line = None

    def check_gold(self, path, p, s, cheats, cap, rew, sav):
        if s.f - 1 in cheats or s.f in cheats or (s.f - 2) in cheats:
            return
        if p.scene == 6 and s.scene == 6 and 'mgold' in p.kv and 'mgold' in s.kv:
            d = s.i('mgold') - p.i('mgold')
            if d:
                self.count('map gold changes')
                mode = s.ints('map')[:1] + p.ints('map')[:1]
                if d == 573:
                    self.count('gold: button code')
                elif d > 0 and s.f - cap <= 3:
                    self.count('gold: capture prize')
                elif d >= 0 and s.f - rew <= 5:
                    self.count('gold: reward')
                elif d < 0 and 2 in mode:
                    self.count('gold: purchase')
                else:
                    self.hit('gold', path, s, 'mgold %d -> %d (%+d), map mode %s, no known path' % (p.i('mgold'), s.i('mgold'), d, s.get('map')))
        g0, g1 = p.i('gold'), s.i('gold')
        if g0 != g1:
            self.count('GameData gold changes')
            if p.scene == 6 and p.i('mgold', None) == g1:
                self.count('GameData gold: map end')
            elif g1 == 1000 and s.i('mission') == 0:
                self.count('GameData gold: NEW GAME')
            elif s.f - sav <= 300 or s.scene == 8 or p.scene == 8:
                self.count('GameData gold: load')
            else:
                self.hit('gold', path, s, 'GameData gold %d -> %d (scene %d -> %d), no known path' % (g0, g1, p.scene, s.scene))

    def check_clock(self, path, p, s, cheats):
        if p.scene != 6 or s.scene != 6:
            return
        a, b = p.ints('day'), s.ints('day')
        if len(a) < 4 or len(b) < 4 or a == b:
            return
        self.count('clock ticks')
        ta = ((a[0] * 24 + a[1]) * 60 + a[2]) * 60 + a[3]
        tb = ((b[0] * 24 + b[1]) * 60 + b[2]) * 60 + b[3]
        if tb < ta:
            self.note('clock', path, s, 'clock set back %s -> %s (opcode 19)' % (p.get('day'), s.get('day')))
            return

        def playing(x):
            m = x.ints('map')
            fl = x.get('mflags', '0').split(',')[0]
            return (m and m[0] not in MAP_PLAY_EXCLUDED) and not (int(fl, 16) & 1) and x.get('paused') != '1'
        if not playing(p) and not playing(s):
            self.hit('clock', path, s, 'clock %s -> %s with map=%s mflags=%s paused=%s' % (p.get('day'), s.get('day'), s.get('map'),
                                                                                           s.get('mflags'), s.get('paused', '0')))

    def check_wall(self, path, s):
        if s.get('uwall'):
            # the game's own map_terrain_at puts these centres in a 0x63 cell (builds with the uwall= field)
            self.hit('wall', path, s, 'units %s: centre in a 0x63 cell (map_terrain_at), stage %s' % (s.get('uwall'), s.get('stage')))
            return
        st = s.ints('stage')
        if not st:
            return
        g = self.t.grid(st[0]) if self.t else None
        if g is None:
            return
        for side in (0, 1):
            v = s.get('u%d' % side)
            if not v:
                continue
            for i, e in enumerate(v.split(',')):
                f, x, z, b = e.split(':')
                f = int(f, 16)
                if not (f & 1) or (f & 0x10):
                    continue
                gx, gz = Terrain.cell(float(x), float(z))
                self.count('unit positions')
                # the state line rounds positions to 0.1: a centre within 0.05 of a cell edge may be in either cell; only a centre
                # whose every candidate cell is 0x63 is reported
                cands = set(Terrain.cell(float(x) + dx, float(z) + dz) for dx in (-0.05, 0.0, 0.05) for dz in (-0.05, 0.0, 0.05))
                if all(0 <= cx < 90 and 0 <= cz < 90 and g[cz * 90 + cx] == 0x63 for cx, cz in cands):
                    self.hit('wall', path, s, 'unit %d.%d (flags %x) at (%s, %s): cell (%d, %d) is 0x63, map %d' % (side, i, f, x, z, gx, gz, st[0]))


def selftest(logs, iso):
    """Each rule must fire on a copy of real logs with one violation written into it (and nothing else must fire)."""
    import copy
    base = [read_log(p) for p in logs]
    t = Terrain(iso)

    def run(mut):
        rows = copy.deepcopy(base)
        mut(rows)
        c = Checker(t)
        for p, r in zip(logs, rows):
            c.run(p, r)
        return sorted(set(h['rule'] for h in c.hits))

    def lines(rows, cond):
        return [(k, i) for k, r in enumerate(rows) for i, (s, _) in enumerate(r) if cond(s)]

    def setk(s, k, v):
        s.kv[k] = v

    def m_gold(rows):
        k, i = lines(rows, lambda s: s.scene == 6 and s.ints('map')[:1] == [0] and 'mgold' in s.kv)[500]
        for s, _ in rows[k][i:]:
            if 'mgold' in s.kv:
                setk(s, 'mgold', str(s.i('mgold') + 100))

    def m_wall(rows):
        g = t.grid(16)
        cell = next(n for n in range(8100) if g[n] == 0x63)
        x, z = -1440 + 32 * (cell % 90) + 16, -1440 + 32 * (cell // 90) + 16
        k, i = lines(rows, lambda s: s.scene == 6 and 'u0' in s.kv)[300]
        s = rows[k][i][0]
        setk(s, 'stage', '16,16')
        setk(s, 'u0', '1:%d.0:%d.0:255' % (x, z))

    def m_arena(rows):
        for r in rows:
            for i in range(1, len(r)):
                if r[i][0].scene == 3 and r[i - 1][0].scene != 3:
                    j = max(n for n in range(i) if r[n][0].scene == 6)
                    setk(r[j][0], 'arena', '99')
                    return

    def m_clock(rows):
        k, i = lines(rows, lambda s: s.scene == 6 and s.ints('map')[:1] == [0])[400]
        a, b = rows[k][i][0], rows[k][i + 1][0]
        for s in (a, b):
            setk(s, 'map', '3,0')
        if a.get('day') == b.get('day'):
            d = b.ints('day')
            setk(b, 'day', '%d,%d,%d,%d' % (d[0], d[1], d[2], (d[3] + 2) % 60 if d[3] < 58 else 0))

    def m_voices(rows):
        setk(rows[0][100][0], 'snd', '65,64,0,65')

    def m_load(rows):
        if len(rows) < 2:
            return
        r = rows[1]
        for i in range(1, len(r)):
            if r[i - 1][0].scene == 8 and r[i][0].scene != 8:
                setk(r[i][0], 'gd', 'deadbeef')
                return

    def m_mission(rows):
        k, i = lines(rows, lambda s: s.scene == 5)[-50]
        for s, _ in rows[k][i:]:
            setk(s, 'mission', str(s.i('mission') + 2))

    ok = True
    clean = run(lambda rows: None)
    print('unchanged logs: %s' % (clean or 'no hits'))
    ok &= not clean
    for rule, mut in (('gold', m_gold), ('wall', m_wall), ('arena', m_arena), ('clock', m_clock), ('voices', m_voices), ('load', m_load),
                      ('mission', m_mission)):
        got = run(mut)
        good = got == [rule]
        ok &= good
        print('%-8s injected: hits %s  %s' % (rule, got, 'PASS' if good else 'FAIL'))
    return 0 if ok else 1


def main_cli(a):
    iso = a.iso
    if getattr(a, 'selftest', False):
        if not iso:
            import gb_common
            iso = gb_common.default_iso()
        return selftest(a.logs, iso)
    if not iso:
        import gb_common
        iso = gb_common.default_iso()
    c = Checker(Terrain(iso))
    for p in a.logs:
        c.run(p)
    by = {}
    for h in c.hits:
        by.setdefault(h['rule'], []).append(h)
    print('checked %d logs: %s' % (len(a.logs), ', '.join('%s %d' % kv for kv in sorted(c.counts.items()))))
    for rule in ('gold', 'wall', 'arena', 'clock', 'voices', 'load', 'mission'):
        hs = by.get(rule, [])
        print('%-8s %s' % (rule, 'OK' if not hs else '%d HIT' % len(hs)))
        for h in hs[:10]:
            print('    %s f=%d: %s' % (h['log'], h['f'], h['msg']))
    for n in c.notes[:10]:
        print('note %s %s f=%d: %s' % (n['rule'], n['log'], n['f'], n['msg']))
    if a.json:
        json.dump({'counts': c.counts, 'hits': c.hits, 'notes': c.notes}, open(a.json, 'w'), indent=1)
    return 1 if c.hits else 0


if __name__ == '__main__':
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument('logs', nargs='+')
    ap.add_argument('--iso')
    ap.add_argument('--json')
    ap.add_argument('--selftest', action='store_true', help='inject one violation per rule into copies of the logs')
    sys.exit(main_cli(ap.parse_args()))
