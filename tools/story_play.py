#!/usr/bin/env python3
"""Story mode helpers on top of autoplay.py: boot to the map scene of mission 1, move the cursor, give orders, fight battles.

Everything here reads the state line of `--autoplay` (port_autoplay.c) and answers with pad presses; see port/docs/playability.md.
"""
import math

from autoplay import run, start  # noqa: F401


def clamp(v, lo, hi):
    return lo if v < lo else hi if v > hi else v


# ---- boot ---------------------------------------------------------------------------------------------------------------------

SKIP_MOVIE = False   # True when the run plays the opening movie (no --movie-file none): START skips it, and a second START is PUSH START


def boot_to_hub(g, hero=0):
    """From power on to the story's first dialogue (scene 5, the hub). The opening movie is off (--movie-file none) unless SKIP_MOVIE."""
    if SKIP_MOVIE:
        g.wait_until(lambda s: s.f >= 420, what='movie frame 240 (START skips it from there)')
        g.press('START', after=120)      # the movie stops and the title screen is up
    g.wait_until(lambda s: s.f >= 400, what='the title screen')
    g.press('START', after=76)   # PUSH START
    g.press('A', after=76)       # NEW GAME
    g.press('A', after=136)      # STORY
    for _ in range(hero):
        g.press('RIGHT', after=20)
    g.press('A')                 # the hero


def story_to_team_menu(g):
    """A every 30 frames through the first story segment until the Team Make Up menu (scene 1) opens."""
    return g.press_until(lambda s: s.scene == 1, 'A', every=30, what='the Team Make Up menu')


def team_menu_to_map(g):
    """B leaves the team menu; the world map's menu is up; START starts the battle (scene 6, the map scene)."""
    g.wait(60)
    g.press('B', after=240)
    return g.press_until(lambda s: s.scene == 6, 'START', every=60, what='the map scene')


def boot_to_map(g):
    boot_to_hub(g)
    story_to_team_menu(g)
    return team_menu_to_map(g)


def map_intro(g):
    """The map scene opens with message windows (map mode 3): A every 40 frames until the free cursor (mode 0, phase 0) is up."""
    return g.press_until(lambda s: s.map_mode == 0 and s.map_phase == 0 and s.f > 0 and s.get('hover', '0.0.0') != '0.0.0',
                         'A', every=40, what='the free cursor on the map')


# ---- the map cursor -----------------------------------------------------------------------------------------------------------

def steer(g, tx, tz, tol=8.0, max_frames=900, log=False):
    """Moves the map cursor (MapScene.pointer.pos) to (tx, tz) with the left stick. +LX is +x; +LY is -z (up on the screen).
    Measured: full stick moves the cursor about 15 units a frame in x and about 26 in z (the camera looks down at an angle)."""
    s = g.state
    for i in range(max_frames):
        x, z = s.ptr
        dx, dz = tx - x, tz - z
        if abs(dx) <= tol and abs(dz) <= tol:
            g.hold('', 2)
            x2, z2 = g.state.ptr
            if abs(tx - x2) <= tol * 1.5 and abs(tz - z2) <= tol * 1.5:
                return g.state
            s = g.state
            continue
        lx = clamp(dx / 0.15 * 0.6, -127, 127) if abs(dx) > tol else 0
        ly = clamp(-dz / 0.26 * 0.6, -127, 127) if abs(dz) > tol else 0
        # a minimum push so that a small error still moves it
        if 0 < abs(lx) < 8:
            lx = 8 * (1 if lx > 0 else -1)
        if 0 < abs(ly) < 8:
            ly = 8 * (1 if ly > 0 else -1)
        pad = 'LX=%d LY=%d' % (round(lx), round(ly))
        if log and i % 10 == 0:
            print('  steer f=%d ptr=(%.1f %.1f) -> (%.1f %.1f) stick %s' % (s.f, x, z, tx, tz, pad))
        s = g.step(pad)
        if s is None:
            raise RuntimeError('the game ended while steering')
    raise TimeoutError('steer: the cursor did not reach (%.0f, %.0f); it is at (%.1f, %.1f)' % (tx, tz, g.state.ptr[0], g.state.ptr[1]))


# ---- orders on the map --------------------------------------------------------------------------------------------------------

def order_from_base(g, base_pos, dest, teams=(0,)):
    """From the free cursor: open the base menu of the base at `base_pos` (its castle), pick the teams (garrison slots) in `teams` and
    send each to `dest` (a base position or a point of the ground): A (menu), A (TEAM COMMAND), then per team RIGHT or LEFT to its slot,
    A (the team), steer, A (the order); then B, B (close the menu: the orders are only carried out once the menu is closed,
    port/docs/team-departure-notes.md)."""
    steer(g, base_pos[0], base_pos[1])
    g.wait(5)
    g.press('A')                                         # the base menu opens (map mode 2, phase 0: TEAM COMMAND, EQUIPMENT, ...)
    g.wait_until(lambda s: s.map_mode == 2, what='the base menu')
    g.wait(110)                                          # it slides in
    g.press('A')                                         # ENTER on TEAM COMMAND
    g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 10, what='"Choose a team."')
    g.wait(20)
    for team in teams:
        while True:
            slot = g.state.ints('menu')[1]
            if slot == team:
                break
            g.press('RIGHT' if team > slot else 'LEFT', after=15)
        g.press('A', after=10)                           # the team: phase 11, "Where should the team go?"
        g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 11, what='"Where should the team go?"')
        steer(g, dest[0], dest[1])
        g.wait(5)
        g.press('A', after=30)                           # the order (back to "Choose a team.")
        g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 10, what='"Choose a team." again')
        g.wait(10)
    g.press('B', after=30)
    g.press('B', after=30)                               # the menu closes, the teams leave
    return g.state


def order_unit(g, idx, dest, log=False):
    """From the free cursor: put the cursor on our unit `idx` (it is out on the map), A (MOVE), steer to `dest`, A (MOVE HERE)."""
    s = g.state
    fl, x, z, base = s.unit(0, idx)
    steer(g, x, z)
    g.wait(5)
    s = g.state
    if log:
        print('  order_unit: cursor', s.ptr, 'hover', s.get('hover'), 'map', s.get('map'))
    g.press('A', after=10)                               # MOVE: the cursor now picks the destination
    g.wait(30)
    s = g.state
    if log:
        print('  after A: map', s.get('map'), 'hover', s.get('hover'))
    steer(g, dest[0], dest[1])
    g.wait(5)
    g.press('A', after=30)                               # MOVE HERE
    return g.state


def popup_active(s):
    """A map popup window (rewards: "MAKHAD was liberated!") is open and waits for a button."""
    v = s.get('popup')
    return bool(v) and any(int(x, 16) & 1 for x in v.split(','))


MAKHAD = (1024.0, 128.0)
OUR_CASTLE = (-416.0, 192.0)


def march_and_fight(g, until, max_frames=120000, log=None, teams_home_hp=None):
    """Lets the orders run: A on every message window and popup of the map scene, battles played by battle_play, nothing otherwise,
    until `until(state)` holds. `log` (a function of the state) is called whenever the scene, the map mode or the node owners change."""
    last = None
    n = 0
    start = g.state.f
    while True:
        s = g.state
        if s is None:
            raise RuntimeError('the game ended')
        if until(s):
            return s
        if s.f - start > max_frames:
            raise TimeoutError('march_and_fight: gave up after %d frames (frame %d, scene %d)' % (max_frames, s.f, s.scene))
        if s.scene == 3:
            if log:
                log(s, 'battle')
            battle_play(g)
            continue
        key = (s.scene, s.get('map'), s.get('nodeown'))
        if key != last:
            if log and s.scene != -2:
                log(s, 'state')
            last = key
        pad = ''
        if (n % 40) < 4 and (s.scene in (5, -2, 1) or (s.scene == 6 and (s.map_mode in (3, 9, 4) or popup_active(s)))):
            pad = 'A'
        g.hold(pad, 1)
        n += 1


def win_mission1(g, log=None):
    """The whole of mission 1: both teams to Makhad; battles; the capture; the results; the story hub; Team Make Up of mission 2.
    Returns the state in the Team Make Up menu (scene 1) with mission = 1."""
    map_intro(g)
    order_from_base(g, OUR_CASTLE, MAKHAD, teams=(0, 1))
    return march_and_fight(g, lambda s: s.scene == 1 and int(s.get('mission', 0)) >= 1, log=log)


def lose_mission1(g, log=None):
    """Mission 1 lost on purpose: only the first team goes to Makhad, the battles are played with the plain attack, and the team does not
    survive the garrison (its marshal's unit is defeated: the script's loss branch, END_MISSION with 0). Returns the state in the Team
    Make Up menu (scene 1) that follows, with mission still 0 (the mission is played again)."""
    map_intro(g)
    order_from_base(g, OUR_CASTLE, MAKHAD, teams=(0,))
    return march_and_fight(g, lambda s: s.scene == 1, log=log)


def hub_menu_ready(g):
    """From the Team Make Up menu: B leaves it; waits until the world map menu is up (START BATTLE, SAVE, CONFIG)."""
    g.wait(60)
    g.press('B', after=240)
    return g.state


def save_game(g, shots=None):
    """At the world map menu (hub): Z (SAVE), A ("PRESS THE A BUTTON TO BEGIN SAVING DATA"), A on "SAVE SUCCESSFUL.", back to the menu."""
    g.press('Z', after=120)
    if shots:
        g.shot(shots + 'save_prompt.png')
        g.wait(3)
    g.press('A', after=90)
    if shots:
        g.shot(shots + 'save_done.png')
        g.wait(3)
    g.press('A', after=60)
    return g.state


def load_game_from_title(g, shots=None):
    """At the title (PUSH START): START, DOWN to LOAD GAME, A; waits for the game's message and presses A on it. Returns the state after."""
    g.press('START', after=76)
    g.press('DOWN', after=30)
    g.press('A', after=120)
    if shots:
        g.shot(shots + 'load_msg.png')
        g.wait(3)
    return g.state


TARGET_BUTTON = ['A', 'Y', 'X']   # the three target slots of the target selection (battle.c, phases 0x15 and 0x16)


def battle_play(g, max_frames=20000, log=False):
    """Plays a battle and its results until the map scene is back (scene 6): A every 40 frames, and when the game asks for a target
    (phases 0x15 and 0x16 of the battle state machine) A, Y or X for the first enemy (or, in phase 0x15, ally) monster that is alive.
    Without it the A presses keep naming slot 0, which may be dead (the game answers with its error sound for ever)."""
    n = 0
    last = None
    for _ in range(max_frames):
        s = g.state
        if s is None:
            raise RuntimeError('the game ended during a battle')
        if s.scene == 6:
            return s
        pad = ''
        if s.scene == 3:
            bat = s.ints('bat')
            hp = s.ints('bhp')
            if bat and bat[0] != last:
                if log:
                    print('  battle phase %02X at frame %d hp %s' % (bat[0], s.f, hp))
                last = bat[0]
            if bat and bat[0] in (0x15, 0x16) and len(hp) == 6:
                base = 3 if bat[0] == 0x16 else 0   # 0x16 picks among the opponents (side 1), 0x15 among the acting side's own monsters
                alive = [i for i in range(3) if hp[base + i] > 0] or [0]
                if (n % 40) < 4:
                    pad = TARGET_BUTTON[alive[0]]
            elif (n % 40) < 4:
                pad = 'A'
        elif (n % 40) < 4:
            pad = 'A'
        g.step(pad)
        n += 1
    raise TimeoutError('battle_play: no map scene after %d frames (frame %d, scene %d)' % (max_frames, g.state.f, g.state.scene))


battle_a_spam = battle_play
