#!/usr/bin/env python3
"""Plays a whole story with --autoplay, mission by mission, one process per mission (port/docs/playability.md, "Story runs").

    python port/tools/story_run.py --out <scratch>/work/story1/run [--story 0] [--from N] [--to N] [--cheats onehit,invincible|none]

Each mission is its own process: the game is started, LOAD GAME loads the save written at the end of the previous process (the start of
this mission), the hub's menu starts the mission, the map scene is played to the end (the teams are steered toward the mission's win
conditions, read from the mission script by story_goals.py; battles are played with the plain attack and the target choice of
story_play.py), and at the Team Make Up menu of the next mission the game is saved at the world map menu and the process quits. Mission 0
starts with NEW GAME and saves at once. So every mission starts from a save loaded into a fresh process, and a run can be resumed from any
mission whose start save exists (`<out>/saves/mNN/`, a copy of the card folder).

Per mission it records (`<out>/results.json`, one entry per process, and a line on stdout): frames, the result (won, lost and retried,
softlock, crash), gold, the roster (owned monsters, unlocked marshals, team levels), the sound voice counts (running, acquired, parked,
driver table; the highest and the last), the number of battles, and a few invariants: the GameData CRC after LOAD GAME equals the one at the
save, `mission` goes up by one per win, no voice count above the 64 AX voices.

Cheats (cheats.md, through --autoplay's CHEAT line): `onehit` (a landed hit beats an enemy monster) and `invincible` (the player's
monsters lose no hit points) keep a 22-mission run to a few hours; `--cheats none` plays without them. Nothing else is changed: every
screen, order and battle goes through the game's own code.

Paths: YUGIOH_EXE (the build), YUGIOH_DISC, FK_SCRIPT (the toolkit's fk_script, default next to the exe). The run is unpaced, muted and
windowed on the second monitor (PORT_WINDOW_POS=2080,100), with its own card folder, settings file and crash folder under --out.

New missions of mods (port/docs/new-missions.md): `--mods-dir <mods>` runs every process with those mods, `--to` can then go past the
retail count, and `--script N=<file.lsc>` reads mission N's goals from the mod's script instead of the disc's (the disc's file of that
number is the story's ending, or nothing):

    python port/tools/story_run.py --out <dir> --from 21 --to 22 --mods-dir <mods> --script 22=<mods>/NewMissionDemo/missions/y23.lsc
"""
import argparse
import json
import os
import random
import re
import shutil
import subprocess
import sys
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import autoplay  # noqa: E402
import story_goals  # noqa: E402
import story_path  # noqa: E402
from story_play import boot_to_hub, popup_active  # noqa: E402
import story_play  # noqa: E402

SAVE_FILE = 'USA/Card A/A4-GYFE-Yu_Gi_Oh_FK.gci'
MISSIONS = [22, 21, 10]    # MissionDef entries per story (game-engine.md 3.3); the last script of each story is its ending


class Softlock(Exception):
    pass


# ---- small helpers ---------------------------------------------------------------------------------------------------------------

def ints(s, key):
    return s.ints(key) if s is not None and key in s.kv else []


def units(s, side):
    """[(index, flags, x, z, base)] of the side's units that exist and are not defeated."""
    v = s.get('u%d' % side)
    out = []
    if not v:
        return out
    n = ints(s, 'units')
    count = n[side] if len(n) > side else 8
    for i, e in enumerate(v.split(',')):
        f, x, z, b = e.split(':')
        f = int(f, 16)
        if side == 0 and i >= count:
            continue
        if f == 0 and side == 1:
            continue
        if f & 0x10:
            continue
        out.append((i, f, float(x), float(z), int(b)))
    return out


def garrisons(s):
    """Per base, the unit indices of its garrison in the order of the base menu's team tiles."""
    v = s.get('gar')
    if v is None:
        return []
    return [[int(u) for u in e.split('.') if u != ''] for e in v.split(',')]


def unit_targets(s):
    v = s.get('ut0')
    return [tuple(float(c) for c in e.split(':')) for e in v.split(',')] if v else []


def dist(a, b):
    return ((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2) ** 0.5


class Recorder:
    """The per-mission numbers that are read off every state line."""

    def __init__(self):
        self.snd_max = [0, 0, 0, 0]
        self.snd_last = [0, 0, 0, 0]
        self.battles = 0
        self.battle_frames = 0
        self.scenes = {}

    def see(self, s):
        if s is None:
            return
        v = ints(s, 'snd')
        if len(v) == 4:
            self.snd_last = v
            self.snd_max = [max(a, b) for a, b in zip(self.snd_max, v)]
        self.scenes[s.scene] = self.scenes.get(s.scene, 0) + 1


class Player:
    """Wraps the Game: every step feeds the recorder and the softlock watch."""

    def __init__(self, g, rec, softlock_frames, log):
        self.g = g
        self.rec = rec
        self.softlock_frames = softlock_frames
        self.log = log
        self.last_key = None
        self.last_change = g.state.f if g.state else 0

    @property
    def s(self):
        return self.g.state

    def step(self, pad=''):
        s = self.g.step(pad)
        if s is None:
            raise RuntimeError('the game ended (crash?)')
        self.rec.see(s)
        key = (s.scene, s.get('map'), s.get('bat'), s.get('hub'), s.get('evt'), s.get('cardmenu'), s.get('mission'), s.get('nodeown'),
               s.get('u0'), s.get('u1'), s.get('bhp'), s.get('title'), s.get('save'), s.get('mv'), s.get('fade'))
        if key != self.last_key:
            self.last_key = key
            self.last_change = s.f
        elif s.f - self.last_change > self.softlock_frames:
            raise Softlock('no change of state for %d frames at frame %d: %s' % (self.softlock_frames, s.f, s.raw[:400]))
        return s

    def hold(self, pad, n):
        for _ in range(n):
            self.step(pad)
        return self.s

    def press(self, pad, hold=4, after=0):
        self.hold(pad, hold)
        return self.hold('', after)

    def until(self, cond, pad='', every=0, max_frames=20000, what=''):
        n = 0
        for _ in range(max_frames):
            s = self.s
            if cond(s):
                return s
            p = pad if (every == 0 or (n % every) < 4) else ''
            self.step(p)
            n += 1
        raise TimeoutError('gave up after %d frames waiting for %s (frame %d scene %d)' % (max_frames, what, self.s.f, self.s.scene))


def steer(g, tx, tz, tol=8.0, max_frames=900):
    """story_play.steer, but a cursor held back by the edge of the map (it stops a few units short of a base at the border) counts as
    arrived when it is within 48 units and stopped moving."""
    try:
        return story_play.steer(g, tx, tz, tol=tol, max_frames=max_frames)
    except TimeoutError:
        x, z = g.state.ptr
        if abs(tx - x) <= 48 and abs(tz - z) <= 48:
            g.hold('', 2)
            return g.state
        raise


# ---- the hub: load, save, start ------------------------------------------------------------------------------------------------

def at_world_menu(s):
    return s.scene == 5 and s.get('hub', '').startswith('0,')


def boot_new_game(p, story):
    boot_to_hub(p.g, hero=story)
    p.until(lambda s: s.scene == 1, 'A', every=30, max_frames=40000, what='the Team Make Up menu (first story segment)')
    return leave_team_menu(p)


def boot_joey(p):
    """Joey's story the game's own way after a finished story (handbook 3.1): LOAD GAME of a clear-data save whose story is over
    (`mission` = the story's count) opens the hero select; the pick keeps `story_clear` and runs the further-hero set-up game_next_hero_setup
    (roster, cards and gold kept; Joey's start monsters at +30 levels per cleared story). The hero select lists Joey only when both
    Yugi's and Seto's bits are set: the Cheats tab's "Offer all three heroes at the hero select" (story_offer:1, mission-select.md)
    raises them only while that screen is up, so the save's own bits are what the new story keeps."""
    g = p.g
    g.pending.append('CHEAT on')
    g.pending.append('CHEAT story_offer:1')
    p.until(lambda s: s.f >= 400, what='the title')
    p.press('START', after=76)
    p.press('DOWN', after=30)
    p.press('A', after=120)
    p.until(lambda s: s.get('title', '').split(',')[0] == '14', 'A', every=60, max_frames=3000, what='the hero select after LOAD GAME')
    p.hold('', 60)
    for _ in range(6):
        if p.s.ints('title')[3] == 2:
            break
        p.press('RIGHT', after=30)
    if p.s.ints('title')[3] != 2:
        raise RuntimeError('Joey is not offered at the hero select: title=%s' % p.s.get('title'))
    p.press('A')
    g.pending.append('CHEAT story_offer:0')
    g.pending.append('CHEAT off')
    p.until(lambda s: s.scene == 1, 'A', every=30, max_frames=40000, what='the Team Make Up menu (first story segment)')
    return leave_team_menu(p)


def leave_team_menu(p):
    """From the Team Make Up menu: B until the world map menu is up."""
    p.hold('', 60)
    p.until(at_world_menu, 'B', every=60, max_frames=3000, what='the world map menu')
    return p.hold('', 200)                # the menu slides in


def save_at_world_menu(p, shots=None):
    """Z (SAVE), then A through the game's save windows; on a card that already has the file the game asks to overwrite with No
    selected, so every step is LEFT (Yes on a question, nothing on a message) then A. Waits until the save context is idle again and
    the world map menu is back. The menu must have settled first: a Z while it slides in is lost and the A that follows is ASSEMBLE TEAM."""
    p.until(at_world_menu, max_frames=2000, what='the world map menu')
    p.hold('', 200)
    for _ in range(3):
        p.press('Z', after=60)
        if not p.s.get('save', '0,').startswith('0,'):
            break
    else:
        raise TimeoutError('Z did not open the save windows: %s' % p.s.get('save'))
    seen = []
    for _ in range(12):
        sv = p.s.get('save', '')
        seen.append(sv)
        if sv.startswith('0,'):
            break
        p.press('LEFT', after=10)
        p.press('A', after=80)
    p.until(lambda s: at_world_menu(s) and s.get('save', '').startswith('0,'), '', max_frames=600, what='the menu after the save')
    p.log('  saved (save states %s)' % ' > '.join(dict.fromkeys(x.split(',choice')[0] for x in seen)))
    p.hold('', 30)
    return p.s


def load_from_title(p):
    """At the title: START, DOWN to LOAD GAME, A; A on the load message; waits for the hub's world map menu."""
    p.until(lambda s: s.f >= 400, what='the title')
    p.press('START', after=76)
    p.press('DOWN', after=30)
    p.press('A', after=120)
    loaded = p.s
    p.press('A', after=200)
    p.until(at_world_menu, 'A', every=60, max_frames=20000, what='the world map menu after LOAD GAME')
    return loaded


def start_mission(p):
    """START at the world map menu; if the game refuses (a deployed marshal without monsters), ASSEMBLE TEAM and back."""
    for attempt in range(3):
        try:
            return p.until(lambda s: s.scene == 6, 'START', every=60, max_frames=1500, what='the map scene')
        except TimeoutError:
            p.log('  START did not start the mission (attempt %d): %s' % (attempt + 1, p.s.raw[:200]))
            # a window may be open: B, then the team menu and back
            p.press('B', after=60)
            if at_world_menu(p.s):
                p.press('A', after=120)
                if p.s.scene == 1:
                    leave_team_menu(p)
    raise TimeoutError('the mission did not start')


# ---- the map scene ---------------------------------------------------------------------------------------------------------------

class MapAI:
    """Sends every team toward the mission's win condition: a base to capture, an enemy unit to beat. Teams in a base go through the
    base menu (TEAM COMMAND), teams out on the map through the move order (A on the unit, A on the destination). A team stays in each
    base whose loss ends the mission while the army has three or more teams."""

    def __init__(self, p, goals, lose_bases, verbose=False, only_marshal=None, protect=()):
        self.p = p
        self.protect = set(protect)      # marshal ids whose team must not be beaten (story_goals.precious_marshals): kept home
        self.goals = goals
        self.lose_bases = lose_bases
        self.verbose = verbose
        self.only_marshal = only_marshal   # send only this marshal's team (the mission is won only when that team beats the goal)
        self.next_think = 0
        self.orders = {}           # unit index -> (frame, destination)
        self.failures = 0
        self.calm_since = None
        self.menu_since = None
        self.defend_sent = {}
        self.defenders = set()
        self.track = {}                  # unit -> (x, z, frame, target) since it last moved
        self.terrain = None              # story_path.Terrain of the map (TERRAIN request at the first think)
        self.terrain_asked = False
        self.start_f = None
        self.detour_logged = False
        self.save_terrain = None         # a file the grid is written to (the run folder)
        self.aside = {}                  # unit -> (until frame, point): a stuck unit stepping aside
        self.rng = random.Random(1)
        self.closed = set()              # (base, base): hops a team failed to make
        self.origin = {}                 # unit -> the base it last left
        self.economy = False             # build a healing facility, heal hurt teams, send badly hurt teams back (economy_step)
        self.retreating = {}             # unit -> the base with HEALING it was sent back to
        self.build_tried = set()
        self.heal_fail = {}              # unit -> frame of a heal that did not take

    def target(self, s):
        own = ints(s, 'nodeown')
        pos = s.node_pos()
        enemies = units(s, 1)
        if self.start_f is None:
            self.start_f = s.f
        # A goal base that is not taken after 15,000 frames may need the other bases first (S14: Dragon Lair sends every team back down
        # until bases 1-4 and 6 are the player's): then the nearest other enemy base comes first.
        if s.f - self.start_f > 15000 and any(k == 'base' for k, _ in self.goals):
            goal_bases = {n for k, n in self.goals if k == 'base'}
            ours = units(s, 0)
            here = (ours[0][2], ours[0][3]) if ours else pos[0]
            others = [pos[i] for i in range(len(own)) if own[i] == 1 and i not in goal_bases]
            if others:
                if not self.detour_logged:
                    self.detour_logged = True
                    self.p.log('  the goal is not taken after 15,000 frames: the other enemy bases first')
                return min(others, key=lambda c: dist(c, here))
        for kind, n in self.goals:
            if kind == 'base' and n < len(own) and own[n] != 0:
                return pos[n]
            if kind == 'garrison' and n < len(own):
                return pos[n]
            if kind == 'unit':
                # a garrisoned enemy unit has flags 0 in the state line (units() skips it): the enemy base whose garrison lists it
                gar = garrisons(s)
                for bb in range(min(len(gar), len(own))):
                    if own[bb] == 1 and n in gar[bb]:
                        return pos[bb]
                for i, f, x, z, b in enemies:
                    if i == n:
                        if not (f & 1):
                            # in a base: the enemy base whose garrison lists it (its own base field is not kept up to date)
                            gar = garrisons(s)
                            for bb in range(min(len(gar), len(own))):
                                if own[bb] == 1 and n in gar[bb]:
                                    return pos[bb]
                        return (x, z)
        # nothing left of the goals (or none known): the nearest enemy base, else the nearest enemy unit
        ours = [u for u in units(s, 0)]
        here = (ours[0][2], ours[0][3]) if ours else (0.0, 0.0)
        cands = [pos[i] for i in range(len(own)) if own[i] == 1]
        if not cands:
            cands = [(x, z) for i, f, x, z, b in enemies]
        if not cands:
            return None
        return min(cands, key=lambda c: dist(c, here))

    def free_cursor(self, s):
        return s.scene == 6 and s.map_mode == 0 and s.map_phase == 0 and not popup_active(s) and ints(s, 'mwin')[7:8] == [0]

    def back_out(self):
        for _ in range(8):
            s = self.p.s
            if s.scene != 6 or self.free_cursor(s):
                return
            if s.map_mode == 1:
                self.p.press('Z', after=20)
            else:
                self.p.press('B', after=20)

    def think(self):
        p = self.p
        if self.terrain is None and not self.terrain_asked:
            self.terrain_asked = True
            p.g.terrain = None
            p.g.pending.append('TERRAIN')
            p.step('')
            if p.g.terrain and p.g.terrain != 'none':
                self.terrain = story_path.Terrain(p.g.terrain)
                if self.save_terrain:
                    with open(self.save_terrain, 'w') as fh:
                        fh.write(p.g.terrain)
                blocked = sum(1 for f in self.terrain.free if not f)
                p.log('  terrain: %d of 8100 cells blocked' % blocked)
        s = p.s
        dest = self.target(s)
        if dest is None:
            return
        own = ints(s, 'nodeown')
        pos = s.node_pos()
        ours = units(s, 0)
        teams = len(ours)
        # teams sitting in a player base: their places in the base's garrison list are the base menu's team tiles
        gar = garrisons(s)
        marsh = ints(s, 'um0')
        bases = {}
        for i, f, x, z, b in ours:
            if not (f & 1) and b < len(own) and own[b] == 0:
                bases.setdefault(b, []).append(i)
        # a base whose loss ends the mission and that stands empty gets a team first (Y15: the enemy turns on JAKHUD at 08:30 while
        # every team is in the other castle)
        # A base whose loss ends the mission and that stands empty gets the fastest team first (Y15: Yami Bakura marches on JAKHUD at
        # about 08:28 and takes it at 08:59:44; only a team of speed class 0 or 1 from the far castle gets there in time). The defender
        # stays there: it is never sent on.
        speed = ints(s, 'usp0')
        if self.only_marshal is None and teams >= 2:
            for lb in self.lose_bases:
                if lb >= len(own) or own[lb] != 0 or (lb < len(gar) and gar[lb]):
                    continue
                if s.f - self.defend_sent.get(lb, -100000) < 4000:
                    continue
                cands = [(speed[u] if u < len(speed) else 9, dist(pos[bb], pos[lb]), bb, k, u)
                         for bb in range(len(gar)) if bb != lb and bb < len(own) and own[bb] == 0 and len(gar[bb]) >= 2
                         for k, u in enumerate(gar[bb]) if u not in self.defenders
                         and not (self.protect and u < len(marsh) and marsh[u] in self.protect)]
                if cands:
                    sp, _, bb, k, u = min(cands)
                    if self.verbose:
                        p.log('  defend: tile %d of base %d (unit %d, speed class %d) -> base %d' % (k, bb, u, sp, lb))
                    self.defend_sent[lb] = s.f
                    self.defenders.add(u)
                    self.orders[u] = (s.f, pos[lb])
                    self.order_from_base(pos[bb], pos[lb], [k])
                    return
        if self.economy and self.economy_step(s, own, pos, gar, ours):
            return
        # Routing by the bases. Units walk straight at their target and the game neither finds paths nor lets a team leave a base toward
        # blocked terrain (map_unit_leave_base: the point at the base's edge toward the target must not be terrain 0x63), so on a map of
        # corridors (Y21's bus terminal) a straight line to the goal can fail two ways: the team never leaves (it waits with flag 0x20)
        # or it stops at a wall. Either failure marks the hop (base it left -> base it was sent to) as closed, and every order goes to the
        # first hop of the shortest open path over the bases (all hops assumed open until one fails), as a player goes base by base.
        flags_of = {i: f for i, f, x, z, b in ours}
        for b, members in bases.items():
            for u in members:
                o = self.orders.get(u)
                if o is not None and (flags_of.get(u, 0) & 0x20) and s.f - o[0] > 600:
                    self.close_hop(b, o[1], pos, 'teams of base %d do not leave' % b)
                    self.orders.pop(u, None)
        base_dest = dest
        for b, members in sorted(bases.items()):
            dest = self.route(b, base_dest, pos)
            if dest is None:
                continue
            if dist(pos[b], dest) < 40:
                continue                 # already there (a garrison goal, or the goal base is ours and the script has not ended yet)
            tiles = gar[b] if b < len(gar) else []
            if self.only_marshal is not None:
                send = [k for k, u in enumerate(tiles) if u < len(marsh) and marsh[u] == self.only_marshal]
            else:
                send = list(range(len(tiles)))
                if self.protect:
                    # the teams whose defeat ends the mission (the hero's) stay in their base while another team can go
                    keep = [k for k in send if tiles[k] < len(marsh) and marsh[tiles[k]] in self.protect]
                    army = ints(s, "units")[0] if ints(s, "units") else teams   # all the army's units, beaten ones too
                    if keep and army > len(keep):
                        # in no-cheat runs (economy) a healthy hero goes too: one team alone loses to a garrison of several
                        if self.economy:
                            keep = [k for k in keep if self.ratio(s, tiles[k]) < 0.85]
                        send = [k for k in send if k not in keep]
                if b in self.lose_bases and teams >= 3 and send and not (self.protect and len(send) < len(tiles)):
                    send = send[:-1]     # one stays home
            # not the defenders, and not teams ordered a moment ago (they leave one by one, and an open base menu holds them back)
            send = [k for k in send if tiles[k] not in self.defenders and not self.recent(tiles[k], dest, s.f, far=True)]
            if self.economy:
                # a hurt team rests (HEALING, or the garrison upkeep) instead of marching; without HEALING only the living monsters
                # count (a beaten one never comes back by resting)
                rest = (lambda u: self.ratio(s, u)) if self.heal_bases(s, own) else (lambda u: self.ratio(s, u, living=True))
                send = [k for k in send if rest(tiles[k]) >= self.SEND_RATIO]
            if not send:
                continue
            if self.verbose:
                p.log('  order: tiles %s of base %d (units %s) -> (%.0f, %.0f)' % (send, b, [tiles[k] for k in send], dest[0], dest[1]))
            for k in send:
                self.orders[tiles[k]] = (s.f, dest)
                self.origin[tiles[k]] = b
            self.order_from_base(pos[b], dest, send)
            return                       # one order per think: the state has changed
        dest = base_dest
        # teams out on the map that are not heading for the destination. Units walk straight at their target and stop at walls, so a
        # unit that has not moved for 600 frames while its target is far counts as blocked toward that target and goes by the bases
        # (the nearest detour first): a player's way through a maze of corridors (Y21).
        tg = unit_targets(s)
        rad = [float(v) for v in s.get('urad0', '').split(',') if v] if s.get('urad0') else []
        sp_cls = ints(s, 'usp0')

        def spd(u):
            return story_path.SPEEDS[sp_cls[u] if u < len(sp_cls) and sp_cls[u] < 5 else 2]

        def others(u):
            # the live units of the player's side out on the map that move_blocked tests (flag 0 set, flag 4 clear)
            return [(ox, oz, rad[k]) for k, of, ox, oz, ob in ours if k != u and (of & 1) and not (of & 0x10) and k < len(rad)]

        for i, f, x, z, b in ours:
            if not (f & 1):
                self.track.pop(i, None)
                continue
            t = tg[i] if i < len(tg) else (x, z)
            tr = self.track.get(i)
            if tr is None or dist((tr[0], tr[1]), (x, z)) > 8 or dist(t, tr[3]) > 8:
                self.track[i] = (x, z, s.f, t)
            elif s.f - tr[2] > (300 if rad else 600) and dist(t, (x, z)) > 40:
                if i in self.origin and self.terrain is None:
                    self.close_hop(self.origin[i], t, pos, 'unit %d stuck at (%.0f, %.0f)' % (i, x, z))
                self.orders.pop(i, None)
                self.track[i] = (x, z, s.f, t)
                if self.terrain is not None:
                    # two teams meeting head on in a corridor block each other for ever (the game pushes units of one side apart but
                    # never lets them pass): the stuck one steps aside to a point it can really walk to (the game's walk simulated,
                    # story_path.escape_point) for a while, then goes on
                    if rad:
                        aside = story_path.escape_point(self.terrain, (x, z), dest, spd(i), rad[i], others(i), self.rng)
                    else:
                        aside = self.terrain.aside((x, z), self.rng)
                    if aside is not None:
                        self.aside[i] = (s.f + 900, aside)
                        if self.verbose:
                            p.log('  unit %d stuck at (%.0f, %.0f) heading (%.0f, %.0f): steps aside to (%.0f, %.0f)' % (i, x, z, t[0], t[1], aside[0], aside[1]))
        for i, f, x, z, b in ours:
            if not (f & 1):
                self.retreating.pop(i, None)
                continue
            if i in self.retreating:
                continue                 # on its way back to a base with HEALING (economy_step)
            if self.only_marshal is not None and (i >= len(marsh) or marsh[i] != self.only_marshal):
                continue
            if i in self.aside and s.f < self.aside[i][0] and dist((x, z), self.aside[i][1]) > 30:
                want = self.aside[i][1]
            elif self.terrain is not None:
                self.aside.pop(i, None)
                if rad and i < len(rad):
                    # a point the game's own walk really reaches (story_path.walk_waypoint): a straight-line test is not enough,
                    # a unit flush against a wall stops for good when its target lies diagonally into the wall (S20)
                    want = story_path.walk_waypoint(self.terrain, (x, z), dest, spd(i), rad[i], others(i))
                else:
                    want = self.terrain.waypoint((x, z), dest)
            else:
                want = self.route(self.origin[i], dest, pos) if i in self.origin else dest
            if want is None:
                continue
            t = tg[i] if i < len(tg) else (x, z)
            if dist(t, want) < 40:
                continue
            if (self.terrain is not None and i in self.track and s.f - self.track[i][2] < 300 and i not in self.aside
                    and dist(t, (x, z)) > 40 and dist(t, dest) < dist((x, z), dest)
                    and (story_path._walk(self.terrain, (x, z), t, spd(i), rad[i], others(i))[1] if rad and i < len(rad)
                         else self.terrain.line_clear((x, z), t))):
                continue                 # on its way to an earlier waypoint, in a clear line, getting nearer
            if i in self.defenders or self.recent(i, want, s.f):
                continue                 # ordered there a moment ago (the target may only be set after the order is carried out)
            if self.verbose:
                p.log('  order: unit %d at (%.0f, %.0f) heading (%.0f, %.0f) -> (%.0f, %.0f)' % (i, x, z, t[0], t[1], want[0], want[1]))
            dest = want
            self.order_unit(i, dest)
            self.orders[i] = (p.s.f, dest)
            return

    # ---- the economy: HEALING (no-cheat runs) -------------------------------------------------------------------------------------
    #
    # A team's hit points carry from battle to battle; in a base they come back by 1 a game minute (+2 per healing facility, the
    # garrison tick of fn_80018D4C), so a team that fights twice in a row loses the second time. A player builds a healing facility
    # (EQUIPMENT, facility 4) in a base and pays 1 gold a hit point there (HEALING, which also brings back a beaten monster), and sends
    # a badly hurt team back. Base menu phases (handbook 3.5): EQUIPMENT 0x14 (menu_slot = facility - 1, menu_item = side) -> 0x16 -> 0x1D;
    # HEALING 0x32 (the garrison tiles) -> 0x33 (the monsters, X marks one) -> 0x34 -> 0x3B.

    SEND_RATIO = 0.6       # a team below this share of its hit points is not sent out while a base with HEALING exists
    HEAL_RATIO = 0.85      # a team in a base with HEALING below this is healed
    BACK_RATIO = 0.4       # a team out on the map below this goes back to the nearest base with HEALING

    @staticmethod
    def unit_hp(s, u):
        hp = (s.get('hp0') or '').split(',')
        mx = (s.get('hpm0') or '').split(',')
        if u >= len(hp) or u >= len(mx) or hp[u] == '-' or mx[u] == '-':
            return None
        return [int(v) for v in hp[u].split(':')], [int(v) for v in mx[u].split(':')]

    def ratio(self, s, u, living=False):
        v = self.unit_hp(s, u)
        if v is None:
            return 1.0
        pairs = [(h, m) for h, m in zip(v[0], v[1]) if m > 0 and (h > 0 or not living)]
        tot = sum(m for h, m in pairs)
        return sum(h for h, m in pairs) / tot if tot else (0.0 if living else 1.0)

    @staticmethod
    def facilities(s):
        return [tuple(int(x) for x in e.split('.')) for e in (s.get('nfac') or '').split(',') if '.' in e]

    def heal_bases(self, s, own):
        fac = self.facilities(s)
        return [b for b in range(min(len(fac), len(own))) if own[b] == 0 and 4 in fac[b]]

    def walk_to(self, s, ours, i, x, z, goal):
        """A waypoint toward `goal` that the game's walk reaches (story_path.walk_waypoint), or the goal itself."""
        if self.terrain is None:
            return goal
        rad = [float(v) for v in s.get('urad0', '').split(',') if v]
        if i >= len(rad):
            return goal
        spc = ints(s, 'usp0')
        sp_ = story_path.SPEEDS[spc[i] if i < len(spc) and spc[i] < 5 else 2]
        oth = [(ox, oz, rad[k]) for k, of, ox, oz, ob in ours if k != i and (of & 1) and not (of & 0x10) and k < len(rad)]
        return story_path.walk_waypoint(self.terrain, (x, z), goal, sp_, rad[i], oth) or goal

    def economy_step(self, s, own, pos, gar, ours):
        gold = int(s.get('gold', 0))
        hb = self.heal_bases(s, own)
        fac = self.facilities(s)
        # 1. no base with HEALING: build one where the army is (the base that must not fall first)
        if not hb and gold >= 1200:
            cands = [b for b in range(min(len(gar), len(own))) if own[b] == 0 and gar[b] and b not in self.build_tried
                     and b < len(fac) and any(v == 0 or v > 7 for v in fac[b])]
            cands.sort(key=lambda b: (b not in self.lose_bases, -len(gar[b])))
            if cands:
                b = cands[0]
                self.build_tried.add(b)
                ok = self.build_facility(pos[b], b, 4, fac[b])
                self.p.log('  economy: healing facility in base %d %s (gold %d -> %s)' % (b, 'built' if ok else 'NOT built', gold, self.p.s.get('gold')))
                return True
        # 2. hurt teams in a base with HEALING
        for b in hb:
            for k, u in enumerate(gar[b] if b < len(gar) else []):
                if self.ratio(s, u) < self.HEAL_RATIO and s.f - self.heal_fail.get(u, -100000) > 4000 and gold >= 50:
                    before = self.ratio(s, u)
                    ok = self.heal_team(pos[b], k)
                    after = self.ratio(self.p.s, u)
                    self.p.log('  economy: HEALING unit %d in base %d: %.2f -> %.2f (gold %d -> %s)' % (u, b, before, after, gold, self.p.s.get('gold')))
                    if not ok or after <= before:
                        self.heal_fail[u] = s.f
                    return True
        # 3. a badly hurt team out on the map goes back to the nearest base with HEALING
        back_to = hb or [k for k in range(len(own)) if own[k] == 0]   # no HEALING yet: the nearest own base (garrison upkeep)
        if back_to:
            for i, f, x, z, bb in ours:
                hero = self.protect and i < len(ints(s, "um0")) and ints(s, "um0")[i] in self.protect
                if (f & 1) and i not in self.retreating and self.ratio(s, i) < (0.6 if hero else self.BACK_RATIO) and i not in self.defenders:
                    b = min(back_to, key=lambda k: dist(pos[k], (x, z)))
                    want = self.walk_to(s, ours, i, x, z, pos[b])
                    self.retreating[i] = b
                    self.p.log('  economy: unit %d at %.2f of its hit points goes back to base %d' % (i, self.ratio(s, i), b))
                    self.order_unit(i, want)
                    self.orders[i] = (self.p.s.f, want)
                    return True
        # a retreating unit whose walk stopped short gets the next waypoint toward its base
        tg = unit_targets(s)
        for i, f, x, z, bb in ours:
            b = self.retreating.get(i)
            if b is None or not (f & 1):
                continue
            t = tg[i] if i < len(tg) else (x, z)
            if dist(t, (x, z)) < 8 and dist((x, z), pos[b]) > 60 and not self.recent(i, pos[b], s.f, frames=600, far=True):
                want = self.walk_to(s, ours, i, x, z, pos[b])
                self.order_unit(i, want)
                self.orders[i] = (self.p.s.f, want)
                return True
        return False

    def open_base_menu(self, base_pos, kind):
        """The base menu of the base at base_pos with its cursor on command `kind` (0 TEAM COMMAND .. 4 HEALING)."""
        p = self.p
        steer(p.g, base_pos[0], base_pos[1])
        p.hold('', 5)
        p.press('A')
        p.until(lambda s: s.map_mode == 2, max_frames=200, what='the base menu')
        p.hold('', 110)
        for _ in range(6):
            if p.s.ints('menu')[2] == kind:
                break
            p.press('DOWN', after=15)
        if p.s.ints('menu')[2] != kind:
            raise TimeoutError('the base menu did not reach command %d' % kind)

    def close_base_menu(self):
        p = self.p
        for _ in range(6):
            if p.s.map_mode != 2:
                return
            p.press('B', after=25)

    def build_facility(self, base_pos, b, facility, fac_now):
        """EQUIPMENT: builds `facility` (1..7) in a free slot of base b. True when the base has it afterwards."""
        p = self.p
        try:
            self.open_base_menu(base_pos, 1)
            p.press('A', after=20)
            p.until(lambda s: s.map_mode == 2 and s.map_phase == 0x14, max_frames=200, what='the build window')
            p.hold('', 20)
            for _ in range(8):
                if p.s.ints('menu')[1] == facility - 1:
                    break
                p.press('DOWN', after=12)
            side = 0 if (fac_now[0] == 0 or fac_now[0] > 7) else 1
            for _ in range(3):
                if p.s.ints('mmon')[1] == side:
                    break
                p.press('RIGHT', after=12)
            p.press('A', after=20)
            if p.s.map_phase != 0x16:
                raise TimeoutError('the game did not offer to build (gold or facility): phase %x' % p.s.map_phase)
            p.press('A', after=30)
            p.until(lambda s: s.map_phase == 0x1D, max_frames=200, what='the build done window')
            p.hold('', 20)
            p.press('A', after=30)
        except (TimeoutError, IndexError) as e:
            p.log('  economy: build failed (%s)' % e)
        self.close_base_menu()
        f = self.facilities(p.s)
        return b < len(f) and facility in f[b]

    def heal_team(self, base_pos, tile):
        """HEALING for the team on garrison tile `tile`: every monster that misses hit points is marked (X) and healed."""
        p = self.p
        ok = False
        try:
            self.open_base_menu(base_pos, 4)
            p.press('A', after=20)
            p.until(lambda s: s.map_mode == 2 and s.map_phase == 0x32, max_frames=200, what='the HEALING team tiles')
            p.hold('', 20)
            for _ in range(12):
                slot = p.s.ints('menu')[1]
                if slot == tile:
                    break
                p.press('RIGHT' if tile > slot else 'LEFT', after=15)
                if p.s.ints('menu')[1] == slot:
                    p.press('DOWN' if tile > slot else 'UP', after=15)
            if p.s.ints('menu')[1] != tile:
                raise TimeoutError('tile %d not selected' % tile)
            p.press('A', after=25)
            p.until(lambda s: s.map_phase == 0x33, max_frames=200, what='the monsters of the team')
            p.hold('', 20)
            for _ in range(3):
                p.press('X', after=12)
                p.press('RIGHT', after=15)
            if p.s.ints('mmon')[2] & 7:
                p.press('A', after=25)
                p.until(lambda s: s.map_phase == 0x34, max_frames=200, what='the HEALING question')
                p.press('A', after=30)
                p.until(lambda s: s.map_phase == 0x3B, max_frames=200, what='HEALING done')
                p.hold('', 20)
                p.press('A', after=30)
                ok = True
        except (TimeoutError, IndexError) as e:
            p.log('  economy: HEALING failed (%s)' % e)
        self.close_base_menu()
        return ok

    @staticmethod
    def base_at(pt, pos):
        """The base at point pt (a unit's target is a point at the base's edge, so within 80 units), or None."""
        best = min(range(len(pos)), key=lambda k: dist(pos[k], pt)) if pos else None
        return best if best is not None and dist(pos[best], pt) < 80 else None

    def close_hop(self, frm, pt, pos, why):
        to = self.base_at(pt, pos)
        if to is None or (frm, to) in self.closed:
            return
        self.closed.add((frm, to))
        if self.verbose:
            self.p.log('  %s: hop base %d -> base %d closed' % (why, frm, to))

    def route(self, frm, dest, pos):
        """The first hop from base frm toward dest over the bases, avoiding closed hops (breadth-first: fewest hops, then the shortest
        straight lines). dest itself when it is not a base or the direct hop is open; None when nothing is open."""
        if self.terrain is not None:
            return self.terrain.waypoint(pos[frm], dest)
        goal = self.base_at(dest, pos)
        if goal is None or goal == frm:
            return dest
        if (frm, goal) not in self.closed:
            return dest
        n = len(pos)
        prev = {frm: None}
        frontier = [frm]
        while frontier and goal not in prev:
            nxt = []
            for a in frontier:
                for k in sorted(range(n), key=lambda k: dist(pos[a], pos[k])):
                    if k not in prev and (a, k) not in self.closed:
                        prev[k] = a
                        nxt.append(k)
            frontier = nxt
        if goal not in prev:
            return None
        k = goal
        while prev[k] != frm:
            k = prev[k]
        return pos[k]

    def recent(self, unit, dest, f, frames=1500, far=False):
        last = self.orders.get(unit)
        return last is not None and f - last[0] < frames and (far or dist(last[1], dest) < 120)

    def order_from_base(self, base_pos, dest, tiles):
        """The base menu: TEAM COMMAND, then for each garrison tile (4 across, 2 down) the team and its destination."""
        p = self.p
        g = p.g
        # the base menu keeps the command it was left on (EQUIPMENT or HEALING after the economy's visits): TEAM COMMAND first
        self.open_base_menu(base_pos, 0)
        p.press('A')
        p.until(lambda s: s.map_mode == 2 and s.map_phase == 10, max_frames=200, what='"Choose a team."')
        p.hold('', 20)
        for team in tiles:
            for _ in range(12):
                slot = p.s.ints('menu')[1]
                if slot == team:
                    break
                # the tiles are 4 across and 2 down: right and left step through them; where right does not move on, down does
                p.press('RIGHT' if team > slot else 'LEFT', after=15)
                if p.s.ints('menu')[1] == slot:
                    p.press('DOWN' if team > slot else 'UP', after=15)
            if p.s.ints('menu')[1] != team:
                raise TimeoutError('the team tile %d could not be selected (at %d)' % (team, p.s.ints('menu')[1]))
            p.press('A', after=10)
            p.until(lambda s: s.map_mode == 2 and s.map_phase == 11, max_frames=200, what='"Where should the team go?"')
            steer(g, dest[0], dest[1])
            p.hold('', 5)
            p.press('A', after=30)
            p.until(lambda s: s.map_mode == 2 and s.map_phase == 10, max_frames=300, what='"Choose a team." again')
            p.hold('', 10)
        p.press('B', after=30)
        p.press('B', after=30)

    def order_unit(self, idx, dest):
        p = self.p
        g = p.g
        # the unit moves: steer onto where it is now, a few times
        for _ in range(4):
            u = [e for e in units(p.s, 0) if e[0] == idx]
            if not u:
                return
            steer(g, u[0][2], u[0][3], tol=10.0, max_frames=300)
            hv = p.s.get('hover', '')
            if hv.startswith('0.%d.' % idx) or hv.startswith('0.'):
                break
        p.hold('', 3)
        p.press('A', after=10)
        p.hold('', 20)
        if p.s.map_phase == 0:
            return                       # the A did not pick the unit
        steer(g, dest[0], dest[1])
        p.hold('', 5)
        p.press('A', after=30)

    def tick(self):
        s = self.p.s
        if s.scene == 6 and s.map_mode in (1, 2) and not popup_active(s):
            # a menu of ours left open (an order cut short by an engagement comes back to the base menu): close it after a while
            if self.menu_since is None:
                self.menu_since = s.f
            elif s.f - self.menu_since > 300:
                self.p.log('  a menu stayed open (map %s): backing out' % s.get('map'))
                self.back_out()
                self.menu_since = None
                return True
        else:
            self.menu_since = None
        if not self.free_cursor(s):
            self.calm_since = None
            return False
        if self.calm_since is None:
            self.calm_since = s.f
        # the map scene's first frame is mode 0 before the intro (mode 3) begins: think only after 150 calm frames
        if s.f - self.calm_since >= 150 and s.f >= self.next_think:
            try:
                self.think()
            except Softlock:
                raise
            except Exception as e:  # noqa: BLE001 (an order cut short: a battle began, a window opened; the state line changed shape)
                if self.p.g.finished or (isinstance(e, RuntimeError) and 'ended' in str(e)):
                    raise
                self.failures += 1
                self.p.log('  order failed (%s); backing out' % e)
                self.back_out()
            self.next_think = self.p.s.f + 300
            return True
        return False


def win_now_ok(s):
    """The game says "Win the current mission now" could start at this frame (cheat2= field 14, cheats.md)."""
    v = s.get('cheat2')
    return bool(v) and v.split(',')[-1] == '1'


def play_mission(p, story, mission, dump_dir, verbose=False, max_frames=400000, out=None, win=False, entry=None, smart=None, protect=False, economy=False,
                 script_txt=None):
    """From the map scene to the next Team Make Up menu (won: mission + 1) or the retry (lost: mission unchanged). With `win` the cheat
    "Win the current mission now" is used as soon as the game offers it (and again every 600 frames if the script's win block returned
    without ending the mission); the teams are still sent out by MapAI meanwhile. `script_txt`: the goals come from this dump (a mod's
    new mission) instead of the disc's script of that number."""
    path = script_txt or (story_goals.script_path(dump_dir, story, mission) if dump_dir else None)
    goals = story_goals.goals_of(path) if path else []
    lose = story_goals.lose_bases(path) if path else []
    only = None
    if path and not story_goals.goals_of(path, False):
        for kind, n in goals:
            if kind == 'unit':
                only = story_goals.required_marshal(path, n)
    p.log('  goals %s, bases that must not fall %s%s' % (goals, lose, '' if only is None else ', only the team of marshal 0x%02X goes' % only))
    precious = story_goals.precious_marshals(path) if (path and protect) else []
    if precious:
        p.log('  teams kept home while another can go: marshals %s' % precious)
    ai = MapAI(p, goals, lose, verbose, only, precious)
    ai.economy = economy
    if out:
        ai.save_terrain = os.path.join(out, 'terrain_s%d_m%02d.hex' % (story, mission))
    n = 0
    start = p.s.f
    last_log = None
    last_win = -100000
    while True:
        s = p.s
        if s.f - start > max_frames:
            raise Softlock('mission not over after %d frames' % max_frames)
        if win and s.scene == 6 and win_now_ok(s) and s.f - last_win >= 600:
            last_win = s.f
            p.g.pending.append('CHEAT win_now')
            if entry is not None:
                entry['win_now'] = entry.get('win_now', 0) + 1
                entry.setdefault('win_now_frame', s.f - start)
            p.log('  %d win now (%s)' % (s.f, s.get('day')))
        if entry is not None and s.scene == 6 and ai.terrain is not None:
            # a player unit out on the map whose position (printed rounded to whole units) is inside blocked ground (terrain 0x63)
            # by more than the rounding: the game never lets a unit stand there (cheats.md, team speed)
            for (i, f, x, z, b) in units(s, 0):
                if f & 1 and all(not ai.terrain.free_at((x + dx, z + dz)) for dx in (-1, 1) for dz in (-1, 1)):
                    entry['blocked_frames'] = entry.get('blocked_frames', 0) + 1
        # the end: the next Team Make Up menu (after a win the hub first plays the next mission's story segment; A there, and A on the
        # world map menu is ASSEMBLE TEAM, so the menu always comes), or the title (the end of the story)
        if s.scene == 1 or s.scene == 8:
            return s
        if s.scene == 3:
            p.rec.battles += 1
            ai.track.clear()             # a unit in a battle stands still: not stuck
            f0 = s.f
            battle_play_p(p, smart=smart)
            p.rec.battle_frames += p.s.f - f0
            continue
        if s.scene == 6 and not s.get('evt'):
            key = (s.get('nodeown'), s.get('mission'))
            if key != last_log:
                last_log = key
                p.log('  %d map %s nodes %s units %s day %s gold %s' % (s.f, s.get('map'), s.get('nodeown'), s.get('units'), s.get('day'), s.get('gold')))
            if ai.tick():
                continue
        pad = ''
        if (n % 40) < 4 and (s.scene in (5, -2, 1) or (s.scene == 6 and (s.map_mode in (3, 9, 4) or popup_active(s) or s.get('evt')))):
            pad = 'A'                    # windows, popups, and a cut-scene the mission script plays in the map scene (S17)
        # after a story's last mission the hub asks to save the clear data with No selected (choice -1): LEFT (Yes) first, and A only
        # once Yes is selected (A on No asks "continue without saving?", whose Yes leaves without writing the clear data)
        if s.scene == 5 and 'choice-1' in s.get('save', ''):
            pad = 'LEFT' if (n % 40) < 4 else ''
        p.step(pad)
        n += 1


class BattleAI:
    """A battle player that uses the game's own commands the way a player would (port/docs/playability.md, "The battle player").

    On each turn of a player monster (phase 5, the command menu; the state line's `bact=` names the acting monster and what the game's
    own menu builder battle_menu_row_build would enable for it) it picks, in this order, the first of:
      1. revive a fallen ally (a special attack of kind 4 or a skill card of effect 1),
      2. heal an ally at or below half its hit points (special kind 2, skill card effect 0),
      3. the special attack when it does damage (kind 0) and the monster has the energy (2),
      4. an attack skill card (category 5..9),
      5. the plain attack (A) on the enemy with the fewest hit points (the one a hit is most likely to finish),
      6. guard (R) when nothing else is possible.
    A command the game refuses (its error sound; the phase stays 5) is crossed off for that turn. The target choice (phases 0x15 own
    side, 0x16 the opponents) picks from the game's own mask of valid targets (`bat` field 5). Everything else (messages, results) is A.
    The rules are the computer player's own priorities (battle_ai_choose: revive, heal, ..., attack), played through the pad."""

    BTN = ['A', 'Y', 'X']        # target slots 0..2 (phases 0x15/0x16) and the item rows 0..2 (phase 8)

    def __init__(self, p, verbose=False):
        self.p = p
        self.verbose = verbose
        self.turn_key = None
        self.plan = None
        self.tried = set()
        self.wait_until = 0
        self.stats = {}
        self.hold_pad = ''
        self.hold_until = 0
        self.phase5_at = None

    def count(self, k):
        self.stats[k] = self.stats.get(k, 0) + 1

    @staticmethod
    def hp_info(s):
        hp = s.ints('bhp')
        mx = []
        for e in (s.get('bid') or '').split(','):
            if ':' in e:
                mx.append(int(e.split(':')[1]))
        if len(mx) != 6:
            mx = [max(1, h) for h in hp]
        return hp, mx

    def decide(self, s):
        act = s.ints('bact')
        if len(act) < 6:
            return None
        mon, can, sp, it, smode, skind = act[0], act[1], act[2], act[3], act[4], act[5]
        hp, mx = self.hp_info(s)
        if len(hp) != 6:
            return None
        own_alive = [i for i in range(3) if mx[i] > 0 and hp[i] > 0]
        own_dead = [i for i in range(3) if mx[i] > 0 and hp[i] == 0]
        hurt = [i for i in own_alive if hp[i] * 2 <= mx[i]]
        foes = [3 + i for i in range(3) if mx[3 + i] > 0 and hp[3 + i] > 0]
        skills = []
        for k, e in enumerate((s.get('bsk') or '').split(',')):
            v = [int(x) for x in e.split(':')] if ':' in e else None
            if v and (it >> k) & 1:
                skills.append((k, v))           # (slot, [id, uses, category, effect, target_mode])
        plans = []
        if own_dead:
            if can & 2 and skind == 4:
                plans.append(('special', 'dead'))
            for k, v in skills:
                if v[3] == 1:
                    plans.append(('item%d' % k, 'dead'))
        if hurt:
            if can & 2 and skind == 2:
                plans.append(('special', 'hurt'))
            for k, v in skills:
                if v[3] == 0 and v[2] not in (5, 6, 7, 8, 9):
                    plans.append(('item%d' % k, 'hurt'))
        if foes:
            if can & 2 and skind in (0, 8):
                plans.append(('special', 'foe'))
            for k, v in skills:
                if 5 <= v[2] <= 9:
                    plans.append(('item%d' % k, 'foe'))
            if can & 1:
                plans.append(('attack', 'foe'))
        plans.append(('guard', None))
        plans.append(('wait', None))
        for pl in plans:
            if pl[0] not in self.tried:
                return pl
        return None

    def pick_target(self, s, phase):
        bat = s.ints('bat')
        mask = bat[4] if len(bat) > 4 else 0
        tside = 0 if phase == 0x15 else 1
        hp, mx = self.hp_info(s)
        cands = [v for v in range(3) if mask & ((1 << v) << (tside * 8))]
        if not cands:
            return None
        role = self.plan[1] if self.plan else 'foe'
        base = 3 * tside
        if role == 'dead':
            dead = [v for v in cands if hp[base + v] == 0]
            if dead:
                return dead[0]
        if role == 'hurt' or tside == 0:
            return min(cands, key=lambda v: (hp[base + v] / max(1, mx[base + v]) if hp[base + v] > 0 else 9, v))
        alive = [v for v in cands if hp[base + v] > 0] or cands
        return min(alive, key=lambda v: (hp[base + v], v))

    def step(self, s, n):
        """The pad for this frame of a battle (scene 3): a chosen button is held for 4 frames, then nothing until the game moved on."""
        if s.f < self.hold_until:
            return self.hold_pad
        pad = self._step(s, n)
        if pad and pad != 'A_SPAM':
            self.hold_pad = pad
            self.hold_until = s.f + 4
            return pad
        return 'A' if pad == 'A_SPAM' else ''

    def _step(self, s, n):
        bat = s.ints('bat')
        if not bat:
            return 'A_SPAM' if (n % 40) < 4 else ''
        phase = bat[0]
        if phase != 5:
            self.phase5_at = None
        elif self.phase5_at is None:
            self.phase5_at = s.f
        if s.f < self.wait_until:
            return ''
        if phase == 5 and s.get('bact'):
            # a press on the frame the phase becomes 5 is lost (battle_turn_step's case 2/3/4 sets phase 5 and returns without reading
            # the pad), so the first press comes one frame later; a lost press would otherwise cross off a command that is enabled
            if s.f <= self.phase5_at:
                return ''
            key = (bat[1], bat[2], bat[3])
            if key != self.turn_key:
                self.turn_key = key
                self.tried = set()
                self.plan = None
            elif self.plan is not None:
                # the command we pressed did not take (the phase is still 5): crossed off for this turn
                self.tried.add(self.plan[0])
                self.plan = None
            self.plan = self.decide(s)
            if self.plan is None:
                # every command was crossed off (a monster under status 0x40 has only attack and one other entry enabled): start over
                self.count('turn_retry')
                self.tried = set()
                self.plan = self.decide(s)
            if self.plan is None:
                return ''
            if self.verbose:
                self.p.log('    battle turn mon %s: %s on %s (hp %s en %s)' % (s.ints('bact')[0], self.plan[0], self.plan[1], s.get('bhp'), s.get('ben')))
            self.wait_until = s.f + 40
            kind = self.plan[0]
            if kind == 'attack':
                return 'A'
            if kind == 'special':
                return 'Z'
            if kind.startswith('item'):
                return 'X'
            if kind == 'guard':
                return 'R'
            return 'B'
        if phase == 8:
            if self.plan and self.plan[0].startswith('item'):
                self.wait_until = s.f + 30
                self.count(self.plan[0][:4] + '_' + self.plan[1])
                return self.BTN[int(self.plan[0][4])]
            self.wait_until = s.f + 30
            return 'B'
        if phase in (0x15, 0x16):
            v = self.pick_target(s, phase)
            self.wait_until = s.f + 30
            if v is None:
                return 'B'
            if self.plan:
                self.count(self.plan[0] if not self.plan[0].startswith('item') else 'item_target')
            return self.BTN[v]
        if phase in (6, 7, 0xB, 0xC):
            return ''
        return 'A_SPAM' if (n % 40) < 4 else ''


def battle_play_p(p, max_frames=30000, smart=None):
    """A battle through the Player (recorder and softlock watch): with `smart` (a BattleAI) its commands, else story_play.battle_play's
    plain attack on the first living target."""
    if smart is not None:
        n = 0
        for _ in range(max_frames):
            s = p.s
            if s.scene == 6 or s.scene not in (3, -2, -1, 0, 6):
                if s.scene != 3:
                    return s
            pad = smart.step(s, n) if s.scene == 3 else ('A' if (n % 40) < 4 else '')
            p.step(pad)
            n += 1
        raise Softlock('battle not over after %d frames' % max_frames)
    return battle_play_plain(p, max_frames)


def battle_play_plain(p, max_frames=30000):
    """story_play.battle_play through the Player (recorder and softlock watch)."""
    TARGET = ['A', 'Y', 'X']
    n = 0
    for _ in range(max_frames):
        s = p.s
        if s.scene == 6 or s.scene not in (3, -2, -1, 0, 6):
            if s.scene != 3:
                return s
        pad = ''
        if s.scene == 3:
            bat = s.ints('bat')
            hp = s.ints('bhp')
            if bat and bat[0] in (0x15, 0x16) and len(hp) == 6:
                base = 3 if bat[0] == 0x16 else 0
                alive = [i for i in range(3) if hp[base + i] > 0] or [0]
                if (n % 40) < 4:
                    pad = TARGET[alive[0]]
            elif (n % 40) < 4:
                pad = 'A'
        elif (n % 40) < 4:
            pad = 'A'
        p.step(pad)
        n += 1
    raise Softlock('battle not over after %d frames' % max_frames)


# ---- assisted missions -----------------------------------------------------------------------------------------------------------

def make_assist_mod(args, story, mission, bases):
    """A one-file mod (port/docs/mods.md, whole-file override) whose mission script no longer ends the mission when one of `bases` falls:
    each `if_base_owner base=<b> owner=enemy taken=L...` of the script's main loop becomes `taken=next`. Built with the toolkit's
    fk_script from the run's own dump; it lives in the run folder only. Used for a mission the scripted player cannot hold (Y15, see
    playability.md "Story runs"); the result says the mission was assisted."""
    src = story_goals.script_path(args.dump_dir, story, mission)
    name = os.path.splitext(os.path.basename(src))[0]
    text = open(src, encoding='utf-8').read()
    n = 0
    for b in bases:
        text, k = re.subn(r'(if_base_owner\s+base=%d\s+owner=enemy\s+taken=)L\d+' % b, r'\1next', text)
        n += k
    if n == 0:
        raise RuntimeError('assist: no "if_base_owner base=%s owner=enemy" condition in %s' % (bases, src))
    root = os.path.join(args.out, 'assist', '%s_%s' % (name, '_'.join(str(b) for b in bases)))
    work = os.path.join(root, 'work')
    files = os.path.join(root, 'mods', 'assist', 'files')
    os.makedirs(work, exist_ok=True)
    os.makedirs(files, exist_ok=True)
    txt = os.path.join(work, name + '.txt')
    open(txt, 'w', encoding='utf-8', newline='\n').write(text)
    subprocess.run([args.fk_script, 'build', txt, '-o', os.path.join(files, name + '.lsc'), '--iso', args.iso], check=True,
                   stdout=subprocess.DEVNULL)
    return os.path.join(root, 'mods'), '%s: %d lose condition(s) on base(s) %s turned off' % (name, n, bases)


# ---- one process per mission ---------------------------------------------------------------------------------------------------

def snapshot(card, out, mission):
    dst = os.path.join(out, 'saves', 'm%02d' % mission)
    shutil.rmtree(dst, ignore_errors=True)
    shutil.copytree(card, dst)
    return dst


def summary(s):
    return {'f': s.f, 'mission': int(s.get('mission', -1)), 'story': int(s.get('story', -1)), 'gold': int(s.get('gold', -1)),
            'gd': s.get('gd'), 'own': s.get('own'), 'lv': s.get('lv'), 'snd': s.get('snd')}


def run_mission(args, story, mission, results):
    """One process: load the start save of `mission` (or NEW GAME for mission 0 without a save), play it, save, quit."""
    out = args.out
    card = os.path.join(out, 'card')
    snap = os.path.join(out, 'saves', 'm%02d' % mission)
    have_save = os.path.exists(os.path.join(snap, SAVE_FILE))
    shutil.rmtree(card, ignore_errors=True)
    # Joey after a finished story (--joey-from): the card of that story's clear-data save, loaded at the title (boot_joey)
    joey = (not have_save) and story == 2 and mission == 0 and bool(getattr(args, 'joey_from', None))
    if have_save:
        shutil.copytree(snap, card)
    elif joey:
        shutil.copytree(args.joey_from, card)
    log_path = os.path.join(out, 'logs', 's%d_m%02d.log' % (story, mission))
    entry = {'story': story, 'mission': mission, 'cheats': args.cheats, 'started': time.strftime('%Y-%m-%d %H:%M:%S')}
    rec = Recorder()
    t0 = time.time()
    env = {'PORT_CRASH_DIR': os.path.join(out, 'crash'), 'PORT_SETTINGS': os.path.join(out, 'settings', 'yugioh_fk.ini')}
    os.makedirs(os.path.join(out, 'settings'), exist_ok=True)
    extra = ['--frames', '2000000']
    # Joey (story 2) is never offered by NEW GAME (handbook 3.1): his first mission starts through the mission select too
    jump = (not have_save) and (mission != 0 or story == 2) and args.jump is not None and not joey
    if jump:
        # mission select (mission-select.md): the game builds the start state of this mission from the earlier missions' scripts
        extra += ['--start-mission', '%s%02d%s' % ('ysj'[story], mission + 1, (',' + args.jump) if args.jump else '')]
    if mission in args.assist and story == args.story:
        mods, what = make_assist_mod(args, story, mission, args.assist[mission])
        extra += ['--mods-dir', mods]
        entry['assist'] = what
    elif args.mods_dir:
        extra += ['--mods-dir', args.mods_dir]   # new missions of mods (new-missions.md)
        entry['mods'] = args.mods_dir
    g = autoplay.start(extra, log_path=log_path, env_extra=env, card=card, exe=args.exe)
    lines = []

    def log(text):
        lines.append(text)
        print(text, flush=True)
        g.say(text[:200])

    p = Player(g, rec, args.softlock, log)
    try:
        if not have_save:
            if mission != 0 and not jump:
                raise RuntimeError('no start save for mission %d in %s' % (mission, snap))
            if joey:
                log('[s%d m%02d] LOAD GAME of a finished story, Joey at the hero select' % (story, mission))
                boot_joey(p)
                entry['joey_from'] = args.joey_from
            elif jump:
                log('[s%d m%02d] MISSION SELECT (--start-mission)' % (story, mission))
                p.until(lambda s: s.scene == 1, 'A', every=30, max_frames=40000, what='the Team Make Up menu after the jump')
                leave_team_menu(p)
                entry['jump'] = True
            else:
                log('[s%d m%02d] NEW GAME' % (story, mission))
                boot_new_game(p, story)
            entry['start'] = summary(p.s)
            save_at_world_menu(p)
            entry['start_saved'] = summary(p.s)
            entry['result'] = 'new game saved'
            g.quit()
            snap = snapshot(card, out, mission)
            json.dump({'gd': entry['start_saved']['gd'], 'mission': entry['start_saved']['mission'], 'gold': entry['start_saved']['gold']},
                      open(os.path.join(snap, 'meta.json'), 'w'))
            return entry
        expect = None
        meta = os.path.join(snap, 'meta.json')
        if os.path.exists(meta):
            expect = json.load(open(meta))
        loaded = load_from_title(p)
        entry['loaded'] = summary(loaded)
        if expect:
            entry['load_gd_ok'] = loaded.get('gd') == expect.get('gd')
            if not entry['load_gd_ok']:
                log('[s%d m%02d] LOAD GAME: GameData CRC %s, saved %s' % (story, mission, loaded.get('gd'), expect.get('gd')))
        log('[s%d m%02d] loaded: mission %s gold %s own %s gd %s' % (story, mission, loaded.get('mission'), loaded.get('gold'), loaded.get('own'), loaded.get('gd')))
        win = False
        if args.cheats != 'none':
            g.pending.append('CHEAT on')
            for c in args.cheats.split(','):
                if c == 'win':
                    win = True                   # cheats v2: "Win the current mission now" on the map (play_mission)
                elif ':' in c:
                    g.pending.append('CHEAT %s' % c)   # any op of cheats.md, e.g. move_speed:4, energy:1
                else:
                    g.pending.append('CHEAT %s:1' % c)
        f0 = p.s.f
        tries = 0
        while True:
            tries += 1
            start_mission(p)
            entry.setdefault('map_start', summary(p.s))
            if args.shots:
                g.shot(os.path.join(args.shots, 's%d_m%02d_t%d_map.png' % (story, mission, tries)))
            smart = BattleAI(p, verbose=args.verbose) if args.battle == 'smart' else None
            s = play_mission(p, story, mission, args.dump_dir, verbose=args.verbose, out=args.out, win=win, entry=entry, smart=smart,
                             script_txt=args.script_txt.get(mission),
                             protect=args.protect == 'on' or (args.protect == 'auto' and 'invincible' not in args.cheats),
                             economy=args.economy == 'on' or (args.economy == 'auto' and 'invincible' not in args.cheats))
            if smart is not None:
                for k, v in smart.stats.items():
                    entry.setdefault('battle_cmds', {})[k] = entry.get('battle_cmds', {}).get(k, 0) + v
            m_now = int(s.get('mission', mission))
            if s.scene == 8:
                entry['result'] = 'story complete' if int(s.get('mission', mission)) > mission else 'title'
                break
            if m_now == mission + 1:
                entry['result'] = 'won' if tries == 1 else 'won after %d tries' % tries
                break
            if m_now != mission:
                entry['result'] = 'mission jumped to %d' % m_now
                break
            log('[s%d m%02d] lost (try %d)' % (story, mission, tries))
            if tries >= args.retries:
                entry['result'] = 'lost %d times' % tries
                break
            if s.scene == 1:
                leave_team_menu(p)
            else:
                p.until(at_world_menu, 'A', every=60, max_frames=20000, what='the world map menu after the loss')
        entry['frames'] = p.s.f - f0
        entry['end'] = summary(p.s)
        if entry['result'].startswith('won'):
            if args.shots:
                g.shot(os.path.join(args.shots, 's%d_m%02d_next_team_menu.png' % (story, mission)))
            if p.s.scene == 1:
                leave_team_menu(p)
            saved = save_at_world_menu(p)
            entry['saved'] = summary(saved)
        g.quit()
    except Softlock as e:
        entry['result'] = 'softlock'
        entry['error'] = str(e)
        log('[s%d m%02d] SOFTLOCK: %s' % (story, mission, e))
        if args.shots:
            g.shot(os.path.join(args.shots, 's%d_m%02d_softlock.png' % (story, mission)))
            g.hold('', 3)
        g.quit()
    except Exception as e:  # noqa: BLE001 (a crash or a tool failure: both are recorded, the run goes on with --keep-going)
        entry['result'] = 'crash' if g.finished or g.proc.poll() is not None else 'tool error'
        entry['error'] = '%s: %s' % (type(e).__name__, e)
        entry['trace'] = traceback.format_exc()[-2000:]
        log('[s%d m%02d] %s: %s' % (story, mission, entry['result'].upper(), entry['error']))
        if args.shots and not g.finished:
            g.shot(os.path.join(args.shots, 's%d_m%02d_error.png' % (story, mission)))
            try:
                g.hold('', 3)
            except Exception:  # noqa: BLE001
                pass
        if not g.finished:
            g.quit()
    finally:
        entry['seconds'] = round(time.time() - t0, 1)
        entry['battles'] = rec.battles
        entry['battle_frames'] = rec.battle_frames
        entry['snd_max'] = rec.snd_max
        entry['snd_last'] = rec.snd_last
        entry['map_failures'] = None
        entry['exit_code'] = g.proc.poll()
        entry['log'] = log_path
        entry['notes'] = lines[-40:]
    if entry.get('saved'):
        nxt = snapshot(card, out, mission + 1)
        json.dump({'gd': entry['saved']['gd'], 'mission': entry['saved']['mission'], 'gold': entry['saved']['gold']}, open(os.path.join(nxt, 'meta.json'), 'w'))
    return entry


def report(out):
    """A markdown table of the last entry per mission in <out>/results.json (playability.md, "Story runs")."""
    res = json.load(open(os.path.join(out, 'results.json')))
    last = {}
    tries = {}
    for e in res:
        if e['result'] == 'new game saved':
            continue
        k = (e['story'], e['mission'])
        last[k] = e
        tries[k] = tries.get(k, 0) + 1
    print('| Mission | Result | Frames | Battles | Gold | Owned monsters, marshals | Voices (max running, acquired, parked, driver) | Load CRC | Cheats | Processes |')
    print('|---|---|---|---|---|---|---|---|---|---|')
    for k in sorted(last):
        e = last[k]
        end = e.get('end') or {}
        res_ = e['result'] + (' (assisted: %s)' % e['assist'] if e.get('assist') else '')
        print('| %s%02d | %s | %s | %s | %s | %s | %s | %s | %s | %d |' % (
            'ysj'[k[0]], k[1] + 1, res_, e.get('frames', '-'), e.get('battles', '-'), end.get('gold', '-'), end.get('own', '-'),
            ','.join(str(v) for v in e.get('snd_max', [])), {True: 'same', False: 'DIFFERENT', None: '-'}[e.get('load_gd_ok')],
            e.get('cheats'), tries[k]))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--out', required=True, help='the run folder (cards, saves, logs, results); outside the repository')
    ap.add_argument('--story', type=int, default=0, help='0 Yugi, 1 Seto, 2 Joey')
    ap.add_argument('--from', dest='first', type=int, default=0, help='first mission (its start save must exist, except 0)')
    ap.add_argument('--to', dest='last', type=int, default=None, help='last mission (default: the story\'s last)')
    ap.add_argument('--cheats', default='onehit,invincible', help='comma list of onehit, invincible, win (cheats v2: win each mission at once), any CHEAT op with a colon (move_speed:4), or none')
    ap.add_argument('--retries', type=int, default=3, help='tries of a lost mission in one process')
    ap.add_argument('--softlock', type=int, default=20000, help='frames without any change of state that count as a softlock')
    ap.add_argument('--keep-going', action='store_true', help='go on after a failed mission when a later start save exists')
    ap.add_argument('--shots', default='', help='screenshot folder (default <out>/shots)')
    ap.add_argument('--exe', default=os.environ.get('YUGIOH_EXE'))
    ap.add_argument('--assist', action='append', default=[], metavar='MISSION:BASE[,BASE]',
                    help='play this mission with a script mod that turns off the lose condition of these bases (Y15: --assist 14:1)')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--protect', choices=('auto', 'on', 'off'), default='off',
                    help='keep the team whose defeat ends the mission (the hero) in its base while another team can go; auto = when '
                         'the cheats do not include invincible')
    ap.add_argument('--economy', choices=('auto', 'on', 'off'), default='off',
                    help='build a healing facility, heal hurt teams with HEALING and send badly hurt teams back (MapAI.economy_step); '
                         'auto = when the cheats do not include invincible')
    ap.add_argument('--battle', choices=('smart', 'plain'), default='smart',
                    help='the battle player: smart (BattleAI: revive, heal, special attacks, skill cards, focus fire) or plain (A on the first target)')
    ap.add_argument('--jump', nargs='?', const='', default=None, metavar='OPTIONS',
                    help='a mission without a start save starts through the mission select (--start-mission, mission-select.md; options '
                         'as there, e.g. "levels=keep,side=0"), is saved at its world map menu, then played from that save')
    ap.add_argument('--joey-from', default=None, metavar='CARD_DIR',
                    help='story 2, mission 0: load this card folder (a clear-data save of a finished story) and pick Joey at the hero '
                         'select the game opens (boot_joey); otherwise --jump starts Joey through the mission select')
    ap.add_argument('--mods-dir', default=None, help='run every process with this mods folder (new missions of mods, new-missions.md)')
    ap.add_argument('--script', action='append', default=[], metavar='N=FILE.lsc',
                    help='mission N\'s goals from this mission script (a mod\'s new mission) instead of the disc\'s file of that number')
    ap.add_argument('--report', action='store_true', help='print the results table of <out> and stop')
    args = ap.parse_args()
    args.out = os.path.abspath(args.out)
    if args.report:
        report(args.out)
        return 0
    for d in ('logs', 'saves', 'crash'):
        os.makedirs(os.path.join(args.out, d), exist_ok=True)
    args.shots = args.shots or os.path.join(args.out, 'shots')
    os.makedirs(args.shots, exist_ok=True)
    exe = args.exe or autoplay.DEFAULT_EXE
    args.exe = exe
    fk = os.environ.get('FK_SCRIPT') or os.path.join(os.path.dirname(exe), 'fk_script.exe')
    iso = os.environ.get('YUGIOH_DISC', autoplay.DEFAULT_ISO)
    args.dump_dir = None
    args.fk_script = fk
    args.iso = iso
    assists = {}
    for a in args.assist:
        m_, b_ = a.split(':')
        assists[int(m_)] = [int(x) for x in b_.split(',')]
    args.assist = assists
    if os.path.exists(fk):
        args.dump_dir = story_goals.dump_scripts(fk, iso, os.path.join(args.out, 'scripts'))
    else:
        print('fk_script not found (%s): the teams go for the nearest enemy base instead of the scripts\' win conditions' % fk)
    args.script_txt = {}
    for a in args.script:
        m_, path_ = a.split('=', 1)
        txt = os.path.join(args.out, 'scripts_mod', 'm%02d.txt' % int(m_))
        os.makedirs(os.path.dirname(txt), exist_ok=True)
        subprocess.run([fk, 'dump', path_, '--no-raw', '-o', txt], check=True, stdout=subprocess.DEVNULL)
        args.script_txt[int(m_)] = txt
    last = args.last if args.last is not None else MISSIONS[args.story] - 1
    res_path = os.path.join(args.out, 'results.json')
    results = json.load(open(res_path)) if os.path.exists(res_path) else []
    m = args.first
    while m <= last:
        e = run_mission(args, args.story, m, results)
        results.append(e)
        json.dump(results, open(res_path, 'w'), indent=1)
        print('[story_run] s%d m%02d: %s, %s frames, %s battles, gold %s, own %s, snd max %s, %.0f s' % (
            args.story, m, e['result'], e.get('frames'), e['battles'], (e.get('end') or e.get('saved') or {}).get('gold'),
            (e.get('end') or e.get('saved') or {}).get('own'), e['snd_max'], e['seconds']), flush=True)
        if e['result'] == 'story complete':
            snapshot(os.path.join(args.out, 'card'), args.out, m + 1)
            print('[story_run] story %d complete: the title screen is back after the ending' % args.story)
            return 0
        if e['result'] == 'new game saved':
            continue                     # the same mission again, now from its save
        if e['result'].startswith('won'):
            m += 1
            continue
        if not args.keep_going:
            return 1
        m += 1
        if not os.path.exists(os.path.join(args.out, 'saves', 'm%02d' % m, SAVE_FILE)):
            print('[story_run] no start save for mission %d: stopping' % m)
            return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
