#!/usr/bin/env python3
"""The game's stat rolls replayed in Python from an HSD_Rand state (docs/glitchbot.md, docs/speedrun-notes.md 2.6).

The tables are read at run time from main.dol on the user's disc (USA GYFEA4 addresses from config/GYFEA4/symbols.txt); nothing from the
disc is written anywhere. The code follows src/game/card_data.c:

  game_data_init (NEW GAME and the boot)  every story's start units (start_units[3][10]) grown to their level, story 0 first
  mission_setup_enemy (the hub's START)   the mission's enemy units (MissionDef.enemy[8]) grown to their level + 30 per cleared story
  roster_grow                             per level: ATK += min + roll(diff), DEF += min + roll(diff), HP += hp + roll(diff), diff = max - min
                                          (no draw when diff is 0); roll(n) = (s32)(n * ((f32) v / 65536.0f))

Rosters are kept per monster id (roster_get(side, id)), so a monster in two units takes the later unit's rolls.
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..'))
from port_paths import DECOMP_ROOT, PORT_ROOT  # noqa: E402
sys.path.insert(0, str(DECOMP_ROOT / 'tools'))   # rng_predict.py is a decomp tool
import rng_predict as rp  # noqa: E402

ADDR = {
    'start_units': 0x8015B000,     # UnitSetup[3][10], 0x11 bytes each
    'monster_defs': 0x80175540,    # MonsterDef[187], 0x3A bytes each
    'exp_table': 0x801781D8,       # u16[100]
    'monster_growth': 0x801782A0,  # GrowthRec[12 * 20], 5 bytes each
    'mission_counts': 0x8015AFFC,  # u8[3]
    'missions': (0x80159118, 0x80159D4C, 0x8015A8F4),   # MissionDef[], 0x8E bytes each (marshal.h)
}
MARSHAL_COUNT = 0x39
MONSTER_COUNT = 0xBB
MAX_LEVEL = 99


class Dol:
    def __init__(self, iso):
        with open(iso, 'rb') as f:
            hdr = f.read(0x440)
            if hdr[:6] != b'GYFEA4':
                raise SystemExit('%s: not the USA disc (GYFEA4)' % iso)
            off = struct.unpack('>I', hdr[0x420:0x424])[0]
            f.seek(off)
            h = f.read(0x100)
            self.secs = []
            for i in range(18):
                o, a, s = (struct.unpack('>I', h[k + 4 * i:k + 4 * i + 4])[0] for k in (0, 0x48, 0x90))
                if s:
                    f.seek(off + o)
                    self.secs.append((a, f.read(s)))

    def read(self, addr, n):
        for a, d in self.secs:
            if a <= addr and addr + n <= a + len(d):
                return d[addr - a:addr - a + n]
        raise KeyError('0x%08X not in main.dol' % addr)


class Tables:
    def __init__(self, iso):
        dol = Dol(iso)
        self.exp = struct.unpack('>100H', dol.read(ADDR['exp_table'], 200))
        g = dol.read(ADDR['monster_growth'], 12 * 20 * 5)
        self.growth = [tuple(g[i * 5:i * 5 + 5]) for i in range(240)]          # min, max, hp, unk3, energy
        d = dol.read(ADDR['monster_defs'], MONSTER_COUNT * 0x3A)
        self.defs = []
        for i in range(MONSTER_COUNT):
            r = d[i * 0x3A:(i + 1) * 0x3A]
            self.defs.append({'growth_class': r[0] & 0xF, 'energy': r[1] & 0xF, 'luck': r[4], 'initiative': r[5],
                              'hp': struct.unpack('>H', r[0xE:0x10])[0], 'atk': struct.unpack('>H', r[0x10:0x12])[0],
                              'def': struct.unpack('>H', r[0x12:0x14])[0]})
        su = dol.read(ADDR['start_units'], 0x210)
        self.start_units = [[self._unit(su, (st * 10 + n) * 0x11) for n in range(10)] for st in range(3)]
        counts = dol.read(ADDR['mission_counts'], 3)
        self.missions = []
        for st in range(3):
            raw = dol.read(ADDR['missions'][st], counts[st] * 0x8E)
            self.missions.append([[self._unit(raw, m * 0x8E + 6 + k * 0x11) for k in range(8)] for m in range(counts[st])])

    @staticmethod
    def _unit(b, o):
        mons = [(b[o + 2 + 5 * k], b[o + 3 + 5 * k]) for k in range(3)]   # (level, id)
        return {'marshal_level': b[o], 'marshal': b[o + 1], 'monsters': mons}

    def exp_to_level(self, exp):
        for level in range(MAX_LEVEL, 0, -1):
            if exp >= self.exp[level - 1]:
                return level
        return 0

    def level_to_exp(self, level):
        return self.exp[min(max(level, 1), MAX_LEVEL) - 1]


class Rng:
    def __init__(self, seed):
        self.s = seed
        self.n = 0

    def draw(self):
        self.s = rp.step(self.s)
        self.n += 1
        return self.s >> 16


def grow(t, rng, mid, level):
    """roster_init_from_def(level, def, roster): the monster's (hp, atk, def) after its growth draws."""
    d = t.defs[mid]
    hp, atk, de = d['hp'], d['atk'], d['def']
    lv = t.exp_to_level(0)
    top = t.exp_to_level(t.level_to_exp(level))
    while lv < top:
        g = t.growth[(lv - 1) // 5 + d['growth_class'] * 20]
        diff = g[1] - g[0]
        if diff > 0:
            a = g[0] + rp.roll(diff, rng.draw())
            b = g[0] + rp.roll(diff, rng.draw())
            atk = min(atk + a, 9999)
            de = min(de + b, 9999)
            hp = min(hp + g[2] + rp.roll(diff, rng.draw()), 9999)
        lv += 1
    return {'id': mid, 'level': top, 'hp': hp, 'atk': atk, 'def': de}


def new_game(t, seed):
    """game_data_init from the state `seed` (the state before its first draw): {monster id: stats} of side 0, and the draws made."""
    rng = Rng(seed)
    out = {}
    for st in range(3):
        for u in t.start_units[st]:
            if u['marshal'] >= MARSHAL_COUNT:
                continue
            for level, mid in u['monsters']:
                if mid < MONSTER_COUNT:
                    out[mid] = grow(t, rng, mid, level)
    return out, rng.n


def enemy_army(t, seed, story, mission, cleared=0):
    """mission_setup_enemy from the state `seed`: {monster id: stats} of side 1 and the draws."""
    rng = Rng(seed)
    out = {}
    for u in t.missions[story][mission]:
        if u['marshal'] >= MARSHAL_COUNT:
            continue
        for level, mid in u['monsters']:
            if mid < MONSTER_COUNT:
                out[mid] = grow(t, rng, mid, level + 30 * cleared)
    return out, rng.n


def team_ids(t, story, slot=0):
    return [mid for _, mid in t.start_units[story][slot]['monsters'] if mid < MONSTER_COUNT]


if __name__ == '__main__':
    import gb_common
    t = Tables(gb_common.default_iso())
    for st in range(3):
        print('story', st, 'team 0', t.start_units[st][0])
    r, n = new_game(t, 0xC8A65D63)
    print('draws', n)
