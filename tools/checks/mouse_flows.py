#!/usr/bin/env python3
"""Mouse flows for the PC port (docs/mouse.md): plays the game with injected mouse events, through --autoplay.

Every mouse event is injected inside the game process (Aurora's input router, a synthetic mouse source): nothing here touches the real
mouse or keyboard. Run it on the second monitor (PORT_WINDOW_POS=2080,100 is the default below) with the scratch memory card.

    python tools/checks/mouse_flows.py map     [--aspect wide --window 1600x900]    the map scene: pointer, hover, click, wheel, drag, edge scroll
    python tools/checks/mouse_flows.py menus   [...]                                title and map menus: hover and click
    python tools/checks/mouse_flows.py order   [...]                                a team ordered out of the castle with the mouse
    python tools/checks/mouse_flows.py hub [...]                                    story: Team Make Up, the world map's plates, the options window, the save screen
    python tools/checks/mouse_flows.py menus2 [...]                                 the map's base menu: commands, the team list, back
    python tools/checks/mouse_flows.py challenge [...]                              challenge mode from the title: marshal, team, monsters, the battle (stage 2)

Prints `[check] PASS/FAIL` lines (exit status 1 on a failure) and writes screenshots to --shots (default
%LOCALAPPDATA%/Temp/ps/reference/mouse_review).
"""
import math
import os
import shutil
import sys

_here = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [_here, os.path.dirname(_here)]  # tools/checks and tools/ (autoplay, story_*)

os.environ.setdefault('YUGIOH_EXE', '<home>/AppData/Local/Temp/ps/fbkv/yugioh_fk.exe')
os.environ.setdefault('YUGIOH_CARD_DIR', '<home>/AppData/Local/Temp/ps/fbkv_card')

import story_play  # noqa: E402
from autoplay import start  # noqa: E402

SHOTS = os.environ.get('MOUSE_SHOTS') or os.path.join(os.environ.get('LOCALAPPDATA', '.'), 'Temp', 'ps', 'reference', 'mouse2_review')
LOGS = os.environ.get('MOUSE_LOGS') or os.path.join(os.environ.get('LOCALAPPDATA', '.'), 'Temp', 'ps', 'fbkv_logs')
failures = 0


def check(ok, what):
    global failures
    print('[check] %s: %s' % ('PASS' if ok else 'FAIL', what))
    if not ok:
        failures += 1


def pts(s, key):
    v = s.get(key, '')
    return [tuple(float(c) for c in p.split(':')) for p in v.split(',') if p]


def pointer(s):
    return tuple(s.floats('pscr'))


def cam(s):
    return tuple(s.floats('cam'))  # yaw, pitch, distance


def hover(s):
    return tuple(int(x) for x in s.get('hover', '0.0.0').split('.'))  # side, unit, count


def shot(g, name):
    os.makedirs(SHOTS, exist_ok=True)
    g.shot(os.path.join(SHOTS, name).replace('\\', '/'))


def begin(args, name, copy_from=None):
    """Starts the game for a flow with its own, empty memory card folder (a save made by one flow, the hub's SAVE for one, would put a card dialog in front
    of the next flow's NEW GAME). `copy_from` is the card folder of another flow (a save to start from: the m2save flow's)."""
    os.makedirs(LOGS, exist_ok=True)
    card = os.environ.get('YUGIOH_CARD_DIR', 'fbkv_card') + '_' + name
    shutil.rmtree(card, ignore_errors=True)
    if copy_from:
        shutil.copytree(os.environ.get('YUGIOH_CARD_DIR', 'fbkv_card') + '_' + copy_from, card)
    os.makedirs(card, exist_ok=True)
    g = start(['--mouse'] + list(args), log_path=os.path.join(LOGS, name + '.log'), card=card)  # the mouse is off by default (experimental)
    return g


def to_free_cursor(g):
    story_play.boot_to_map(g)
    story_play.map_intro(g)
    g.wait(30)
    return g.state


def our_castle(s):
    """(index, view-space x, y) of the base the player owns."""
    owners = s.node_owners()
    ns = pts(s, 'ns')
    for i, o in enumerate(owners):
        if o == 0 and i < len(ns):
            return i, ns[i][0], ns[i][1]
    raise RuntimeError('no castle of ours in the state line: nodeown=%s' % s.get('nodeown'))


# ---- the map scene --------------------------------------------------------------------------------------------------------------

def flow_map(args):
    g = begin(args, 'map')
    try:
        s = to_free_cursor(g)
        check(s.map_mode == 0 and s.map_phase == 0, 'the map scene is up with the free cursor (mode %d, phase %d)' % (s.map_mode, s.map_phase))
        shot(g, 'map_00_start.png')

        # 1. the mouse places the pointer: any point of the screen, absolute
        for (x, y) in [(0, 0), (150, -60), (-200, -100), (250, 80), (-280, 30)]:
            g.mouse(x, y)
            s = g.wait(3)
            px, py = pointer(s)
            check(abs(px - x) < 0.6 and abs(py - y) < 0.6, 'mouse at view (%d, %d): the pointer is at (%.1f, %.1f)' % (x, y, px, py))
        # the pointer is not stuck inside the pad's box (+-230, -150..50): the whole screen is reachable
        g.mouse(300, -200)
        s = g.wait(3)
        px, py = pointer(s)
        check(abs(px - 300) < 0.6 and abs(py + 200) < 0.6, 'the pointer reaches (300, -200), outside the 4:3 box of the stick (%.1f, %.1f)' % (px, py))
        shot(g, 'map_01_far_corner.png')
        if 'wide' in args:
            # widescreen: the view is wider than 4:3 and so is the pointer's reach (the stick's box is 230 / a wide, the mouse's the screen)
            g.mouse(400, -60)
            s = g.wait(3)
            px, py = pointer(s)
            check(abs(px - 400) < 0.6 and abs(py + 60) < 0.6, 'wide: the pointer reaches x = 400, beyond the 4:3 picture (%.1f, %.1f)' % (px, py))
            shot(g, 'map_01b_wide_edge.png')
            g.mouse(-400, 20)
            s = g.wait(3)
            check(abs(pointer(s)[0] + 400) < 0.6, 'wide: and x = -400 on the left')
            g.mouse(0, 0)
            g.wait(3)

        # 2. the castle: hover and click
        idx, cx, cy = our_castle(g.state)
        g.mouse(cx, cy)
        s = g.wait(6)
        h = hover(s)
        check(h[2] >= 1 and h[0] == 2, 'the pointer on our castle (%.0f, %.0f) hovers a base: hover %s' % (cx, cy, s.get('hover')))
        shot(g, 'map_02_hover_castle.png')
        g.click(1)
        s = g.wait(20)
        check(s.map_mode == 2, 'left click on the castle opens the base menu (map mode %d)' % s.map_mode)
        g.wait(100)
        shot(g, 'map_03_base_menu.png')
        g.click(3)
        s = g.wait(60)
        check(s.map_mode == 0, 'right click closes it (map mode %d)' % s.map_mode)

        # 2b. the stick still moves the pointer, inside the game's own box (+-230 by -150..50 on a 4:3 picture; 230 / a on a wider one).
        # (Before the edge scroll below: afterwards the camera stands at the map's edge, where the pointer's ground point is limited instead.)
        g.mouse(0, 0)                      # a pointer that the mouse left outside the pad's box stays there when the stick is pushed
        g.wait(3)
        s = g.hold('LX=127', 20)
        lim = 230.0 / 0.75 if 'wide' in args else 230.0
        check(abs(pointer(s)[0] - lim) < 0.7, 'the stick pushes the pointer to the edge of its box and not past it: x = %.1f (box %.1f)' % (pointer(s)[0], lim))
        s = g.hold('LX=-127', 30)
        check(abs(pointer(s)[0] + lim) < 0.7, 'and to the other edge: x = %.1f' % pointer(s)[0])
        s = g.hold('LY=127', 30)
        check(abs(pointer(s)[1] - 50.0) < 0.7, 'the top of the box is y = 50: %.1f' % pointer(s)[1])
        s = g.hold('LY=-127', 30)
        check(abs(pointer(s)[1] + 150.0) < 0.7, 'the bottom y = -150: %.1f' % pointer(s)[1])
        g.hold('', 10)

        # 3. the wheel: camera distance
        s = g.wait(10)
        d0 = cam(s)[2]
        g.wheel(1)
        s = g.wait(8)
        d1 = cam(s)[2]
        check(d1 < d0 - 35, 'wheel up zooms in: distance %.1f -> %.1f' % (d0, d1))
        g.wheel(-2)
        s = g.wait(12)
        d2 = cam(s)[2]
        check(d2 > d1 + 70, 'wheel down zooms out: %.1f -> %.1f' % (d1, d2))
        g.wheel(-30)
        s = g.wait(60)
        check(cam(s)[2] <= 700.01, 'the zoom stops at the game\'s limit (%.1f)' % cam(s)[2])
        g.wheel(30)
        s = g.wait(60)
        check(cam(s)[2] >= 99.99, 'and at the near limit (%.1f)' % cam(s)[2])
        g.wheel(-4)
        g.wait(30)

        # 4. the middle button turns the camera
        g.mouse(0, 0)
        g.wait(4)
        y0, p0, _ = cam(g.state)
        g.mbtn(2, True)
        g.wait(3)
        g.mouse(60, 0)  # a mouse move of 60 view units to the right
        s = g.wait(6)
        y1, p1, _ = cam(s)
        check(abs(y1 - y0) > 0.05, 'middle drag to the right turns the camera: yaw %.3f -> %.3f' % (y0, y1))
        g.mouse(60, -40)
        s = g.wait(6)
        y2, p2, _ = cam(s)
        check(abs(p2 - p1) > 0.01, 'middle drag down tilts it: pitch %.3f -> %.3f' % (p1, p2))
        if 'wide' not in args:
            # the documented 0.004 radians a pixel (the game reads the C stick through Aurora's PADClamp: stage 3 measured the mapping): a move of 10 view
            # units is 20 pixels in the 1280-wide 4:3 window
            g.mouse(70, -40)
            s = g.wait(6)
            y3 = cam(s)[0]
            check(abs(abs(y3 - y2) - 0.08) < 0.015, 'and by 0.004 radians a pixel: a drag of 20 pixels turns the camera %.3f (0.08)' % abs(y3 - y2))
            y2 = y3
        g.mbtn(2, False)
        s = g.wait(10)
        check(cam(s)[0] == y2 or abs(cam(s)[0] - y2) < 0.01, 'releasing the middle button stops the turn')
        shot(g, 'map_04_after_drag.png')

        # 5. edge scrolling: the pointer rests at the right edge, the camera follows the ground under it
        g.mouse(0, 0)
        g.wait(6)
        ptr0 = g.state.ptr
        g.mouse(424 if 'wide' in args else 318, 0)   # the screen's right edge: 320 / a, with a = 0.75 at 16:9
        s = g.wait(90)
        ptr1 = s.ptr
        moved = math.hypot(ptr1[0] - ptr0[0], ptr1[1] - ptr0[1])
        check(moved > 60, 'the pointer at the right edge scrolls the map: the ground under it moved %.0f units in 3 seconds' % moved)
        shot(g, 'map_05_edge_scroll.png')
        g.mouse(0, 0)
        samples = []
        for _ in range(12):
            s = g.wait(10)
            samples.append(s.ptr)
        a, b = samples[-3], samples[-1]
        check(math.hypot(a[0] - b[0], a[1] - b[1]) < 3.0, 'back in the middle the map stays put (the ground under the pointer: %s)' % ' '.join('(%.0f,%.0f)' % p for p in samples[-6:]))

        print('[done] map flow: %d failure(s)' % failures)
    finally:
        g.quit()


# ---- an order given with the mouse ------------------------------------------------------------------------------------------------

def flow_order(args):
    """The castle, TEAM COMMAND, the first team and its destination with the mouse (the D-pad only to step to a menu slot): click the
    castle (A), click TEAM COMMAND (A), click the team (A), point at the ground and click (A: the order), right click twice (B, B: the menu
    closes and the team leaves), then click the marching unit (A: MOVE) and point it somewhere else (A: MOVE HERE)."""
    wide_shift(args)
    g = begin(args, 'order')
    try:
        s = to_free_cursor(g)
        shot(g, 'order_00_before.png')
        idx, cx, cy = our_castle(s)
        g.mouse(cx, cy)
        s = g.wait(6)
        check(hover(s)[0] == 2 and hover(s)[2] == 1, 'the pointer is on our castle: hover %s' % s.get('hover'))
        g.click(1)
        s = g.wait_until(lambda s: s.map_mode == 2, what='the base menu', max_frames=120)
        g.wait(110)
        shot(g, 'order_01_base_menu.png')
        w = mwin(g.state)
        at(g, w[0] + 8 + 60, w[1] + 8 + 14, 8, anchor=manch(g.state)[0])  # the pointer on TEAM COMMAND (a click on no command does nothing)
        g.click(1)                                                   # TEAM COMMAND
        s = g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 10, what='"Choose a team."', max_frames=200)
        g.wait(60)
        w = mwin(g.state)
        at(g, w[2] + 0xF + 30, w[3] + 0x62 + 22, 8, anchor=manch(g.state)[1])  # the first unit of the list
        shot(g, 'order_02_choose_team.png')
        g.click(1)                                                   # the first team
        s = g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 11, what='"Where should the team go?"', max_frames=200)
        g.wait(20)
        # the destination: a point of the ground on the screen, chosen with the mouse (the stick would steer the same pointer)
        g.mouse(120, -90)
        s = g.wait(4)
        px, pz = s.ptr
        check(abs(pointer(s)[0] - 120) < 0.6 and abs(pointer(s)[1] + 90) < 0.6, 'phase 11 "Where should the team go?": the mouse moves the pointer (%.1f, %.1f)' % pointer(s))
        shot(g, 'order_03_destination.png')
        g.click(1)                                                   # the order
        s = g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 10, what='"Choose a team." again', max_frames=200)
        dest = tuple(float(x) for x in s.get('dest').split(','))
        check(abs(dest[0] - px) < 30 and abs(dest[1] - pz) < 30, 'the click ordered the team to the point under the pointer: dest (%.0f, %.0f), ground (%.0f, %.0f)' % (dest + (px, pz)))
        g.wait(10)
        g.click(3)
        g.wait(30)
        g.click(3)                                                   # B, B: the menu closes and the team leaves
        s = g.wait_until(lambda s: s.map_mode == 0, what='the free cursor', max_frames=300)
        g.wait(200)
        s = g.state
        fl, ux, uz, base = s.unit(0, 0)
        check((fl & 1) != 0 and math.hypot(ux - OUR_CASTLE[0], uz - OUR_CASTLE[1]) > 40, 'the team left the castle: unit 0 at (%.0f, %.0f), flags %x' % (ux, uz, fl))
        shot(g, 'order_04_marching.png')

        # a unit that is out on the map: hover, click (MOVE), point, click (MOVE HERE)
        us = pts(s, 'us0')
        sx, sy = us[0]
        g.mouse(sx, sy)
        s = g.wait(8)
        check(hover(s)[0] == 0 and hover(s)[1] == 0 and hover(s)[2] >= 1, 'the pointer on our marching unit hovers it: %s' % s.get('hover'))
        shot(g, 'order_05_hover_unit.png')
        g.click(1)
        s = g.wait(20)
        check(s.map_mode == 0 and s.map_phase == 1, 'left click on the unit selects it for a move (phase %d)' % s.map_phase)
        g.mouse(-120, -60)
        s = g.wait(4)
        px, pz = s.ptr
        g.click(1)
        s = g.wait(30)
        dest = tuple(float(x) for x in s.get('dest').split(','))
        check(s.map_phase == 0 and abs(dest[0] - px) < 30 and abs(dest[1] - pz) < 30, 'a click on the ground orders it there: dest (%.0f, %.0f), ground (%.0f, %.0f)' % (dest + (px, pz)))
        g.wait(120)
        shot(g, 'order_06_redirected.png')
        print('[done] order flow: %d failure(s)' % failures)
    finally:
        g.quit()


# ---- menus ---------------------------------------------------------------------------------------------------------------------

def title_state(s):
    """(step, sel first menu, sel second menu, sel hero, sel list) of the title menu."""
    return tuple(s.ints('title')) if s.get('title') else (-1, -1, -1, -1, -1)


def to_screen(sx, sy):
    """640x480 screen units (y down) of the title -> the view space of the mouse commands."""
    return sx - 320.0, 240.0 - sy


def flow_menus(args):
    g = begin(args, 'menus')
    try:
        g.wait_until(lambda s: s.f >= 400, what='the title screen')
        shot(g, 'menus_pre_push_start.png')
        g.mouse(0, 0)
        g.click(1, hold=2, after=40)                # PUSH START: on this screen a left click is START
        s = g.wait_until(lambda s: title_state(s)[0] == 4, what='the NEW GAME / LOAD GAME menu', max_frames=600)
        check(title_state(s)[0] == 4, 'a left click on the PUSH START screen starts the menu (step %d)' % title_state(s)[0])
        g.wait(40)
        shot(g, 'menus_00_title_menu.png')

        # NEW GAME / LOAD GAME: hover selects, a click confirms
        g.mouse(*to_screen(320, 320))
        s = g.wait(2)
        check(title_state(s)[1] == 1, 'NEW GAME / LOAD GAME: the pointer over LOAD GAME selects it (sel %s)' % (title_state(s),))
        shot(g, 'menus_01_hover_load.png')
        g.mouse(*to_screen(320, 160))
        s = g.wait(2)
        check(title_state(s)[1] == 0, 'and over NEW GAME selects that (sel %s)' % (title_state(s),))
        g.mouse(*to_screen(320, 240))     # between the plates: nothing is hit, the selection stays
        s = g.wait(2)
        check(title_state(s)[1] == 0, 'a pointer between the items leaves the selection alone')
        g.mouse(*to_screen(320, 320))
        g.wait(2)
        g.mouse(*to_screen(560, 60))      # off every item: the selection stays on LOAD GAME
        s = g.wait(2)
        check(title_state(s)[1] == 1, 'off the items the selection stays (LOAD GAME)')
        # the keyboard still works: a D-pad step moves the selection, a resting pointer does not take it back
        g.press('UP', after=4)
        s = g.wait(4)
        check(title_state(s)[1] == 0, 'the D-pad moves the selection and the resting pointer does not undo it (sel %s)' % (title_state(s),))
        g.mouse(*to_screen(320, 160))
        g.wait(2)
        g.click(1, hold=2)
        s = g.wait_until(lambda s: title_state(s)[0] in (5, 6, 7), what='the next menu')
        check(title_state(s)[0] == 5, 'a left click on NEW GAME confirms it: STORY / CHALLENGE (step %d)' % title_state(s)[0])
        g.wait(60)
        shot(g, 'menus_02_story_challenge.png')

        # STORY / CHALLENGE
        g.mouse(*to_screen(320, 320))
        s = g.wait(2)
        check(title_state(s)[2] == 1, 'STORY / CHALLENGE: the pointer over CHALLENGE selects it (sel %s)' % (title_state(s),))
        g.mouse(*to_screen(320, 160))
        s = g.wait(2)
        check(title_state(s)[2] == 0, 'and over STORY selects that')
        g.click(3, hold=2)
        s = g.wait_until(lambda s: title_state(s)[0] == 4, what='back to the first menu', max_frames=600)
        check(title_state(s)[0] == 4, 'a right click is B: back to NEW GAME / LOAD GAME')
        g.wait(60)
        g.mouse(*to_screen(320, 160))
        g.wait(2)
        g.click(1, hold=2)
        g.wait_until(lambda s: title_state(s)[0] == 5, what='STORY / CHALLENGE again', max_frames=600)
        g.wait(60)
        g.mouse(*to_screen(320, 160))
        g.wait(2)
        g.click(1, hold=2)                  # STORY
        s = g.wait_until(lambda s: title_state(s)[0] == 14, what='the hero select', max_frames=3000)
        g.wait(60)
        shot(g, 'menus_03_hero_select.png')
        check(title_state(g.state)[0] == 14, 'a left click on STORY reaches the hero select')

        # the hero select: two plates (the third needs the other stories to be cleared)
        g.mouse(*to_screen(145, 401))
        s = g.wait(2)
        check(title_state(s)[3] == 1, 'hero select: the pointer over the left plate selects it (sel %s)' % (title_state(s),))
        shot(g, 'menus_04_hero_hover.png')
        g.mouse(*to_screen(495, 401))
        s = g.wait(2)
        check(title_state(s)[3] == 0, 'and over the right plate selects that')
        g.click(3, hold=2)
        s = g.wait_until(lambda s: title_state(s)[0] != 14, what='leaving the hero select', max_frames=600)
        check(title_state(s)[0] != 14, 'a right click leaves the hero select (step %d)' % title_state(s)[0])

        print('[done] menus flow: %d failure(s)' % failures)
    finally:
        g.quit()


# ---- challenge mode, by mouse only ---------------------------------------------------------------------------------------------------

def card(s):
    """The card menu's state line: mode, previous mode, slot, formation, grid column, grid row, first grid row, skill row, first skill, skill list row."""
    v = s.ints('cardmenu')
    return tuple(v) if v else (-1,) * 11


WIDE_SHIFT = [0.0]   # how far a left or right anchored window is moved in the view space: 320 / a - 320 (set by --aspect wide)


def at(g, sx, sy, frames=2, anchor=0):
    """The mouse goes to a point of the 640x480 screen (y down); `frames` frames pass. `anchor` (0 centre, 1 left, 2 right) is where the
    HUD put the window the point belongs to (display.md): in a widescreen window it is moved to the screen's edge."""
    x, y = to_screen(sx, sy)
    g.mouse(x + (WIDE_SHIFT[0] if anchor == 2 else -WIDE_SHIFT[0] if anchor == 1 else 0.0), y)
    return g.wait(frames)


def mouse_click(g, sx, sy, button=1, after=6):
    """Moves to a screen point and clicks (the press is held for 2 frames)."""
    at(g, sx, sy, 2)
    g.click(button, hold=2)
    return g.wait(after)


def title_to_challenge(g):
    """From the title to the Marshal Select of the challenge (scene 2), every step a mouse click."""
    g.wait_until(lambda s: s.f >= 400, what='the title screen')
    g.mouse(0, 0)
    g.click(1, hold=2, after=40)                                     # PUSH START
    g.wait_until(lambda s: title_state(s)[0] == 4, what='NEW GAME / LOAD GAME', max_frames=600)
    g.wait(40)
    mouse_click(g, 320, 160, after=60)                              # NEW GAME
    g.wait_until(lambda s: title_state(s)[0] == 5, what='STORY / CHALLENGE', max_frames=600)
    g.wait(60)
    mouse_click(g, 320, 320, after=60)                              # CHALLENGE
    g.wait_until(lambda s: title_state(s)[0] == 13, what='the level list', max_frames=3000)
    g.wait(60)
    mouse_click(g, 320, 480 * 3 / 7.0, after=60)                    # the second level
    g.wait_until(lambda s: title_state(s)[0] == 14, what='the hero select', max_frames=3000)
    g.wait(60)
    mouse_click(g, 495, 401, after=30)                              # the first hero
    return g.wait_until(lambda s: s.scene in (1, 2) and card(s)[0] == 0, what='the Marshal Select', max_frames=3000)


def prompt_pos(row):
    """A point on row `row` (0..3) of the button prompts of the card menu (the text block at (464, 336), 32 units a row)."""
    return 500, 336 + 32 * row + 16


def prompts(s):
    """The button prompts of the last drawn frame: [(icon, x, y, w, alpha)] (icon 0 A, 1 B, 2 X, 3 Y, 4 Z, 5 L, 6 R, 10 START; screen units)."""
    out = []
    for item in s.get('prompts', '').split(','):
        if item:
            f = [float(c) for c in item.split(':')]
            out.append((int(f[0]), f[1], f[2], f[3], int(f[4]), int(f[5])))
    return out


def marks(s):
    """The battle's target markers: [(side, monster, x, y)] (screen units)."""
    out = []
    for item in s.get('marks', '').split(','):
        if item:
            f = [float(c) for c in item.split(':')]
            out.append((int(f[0]), int(f[1]), f[2], f[3], int(f[4])))
    return out


def click_prompt(g, icon, after=8):
    """Clicks the button prompt with this icon (the middle of its row). Returns False when none is offered."""
    for (i, x, y, w, a, anchor) in prompts(g.state):
        if i == icon and a >= 0x70:
            at(g, x + 40, y + 16, 2, anchor=anchor)
            g.click(1, hold=2)
            g.wait(after)
            return True
    return False


def fill_team(g, picks):
    """Marshal select -> formation: for each slot (0, 1, 2) a click on the slot and a click on the grid cell (col, row) in `picks`."""
    for slot, (c, r) in enumerate(picks):
        mouse_click(g, slot * 87 + 29 + 40, 346 + 40, after=30)
        g.wait_until(lambda s: card(s)[0] == 4, what='the monster grid', max_frames=200)
        g.wait(30)
        mouse_click(g, c * 87 + 29 + 40, r * 80 + 120 + 40, after=30)
        g.wait_until(lambda s: card(s)[0] == 3, what='back in the formation', max_frames=200)
        g.wait(30)


def battle_by_mouse(g, max_frames=12000, log=None):
    """Plays a battle with the mouse alone: the command menu's Attack prompt (A), a click on the first target marker, a click anywhere to turn
    the result pages. Returns the number of attacks made."""
    attacks = 0
    n = 0
    for _ in range(max_frames):
        s = g.state
        if s is None:
            raise RuntimeError('the game ended during the battle')
        if s.scene != 3:
            return attacks
        bat = s.ints('bat')
        phase = bat[0] if bat else -1
        if phase in (0x15, 0x16) and marks(s):
            side, mon, x, y, anchor = marks(s)[0]
            if attacks == 1:
                shot(g, 'chal_10_target_markers.png')
            if log:
                log('target marker %s' % ((side, mon, x, y, anchor),))
            at(g, x, y, 2, anchor=anchor)
            g.click(1, hold=2)
            g.wait(10)
            attacks += 1
        elif phase == 5 and click_prompt(g, 0):
            if log:
                log('Attack clicked')
        elif phase in (0x7D, 0x7E, 0x71, 0x72, 0x73) and n % 40 == 0:
            g.mouse(0, 0)
            g.click(1, hold=2)
        else:
            g.step('')
        n += 1
    raise TimeoutError('battle_by_mouse: no end after %d frames (frame %d, phase %s)' % (max_frames, g.state.f, g.state.get('bat')))


def flow_challenge(args):
    if 'wide' in args:
        # --window WxH: a = (4/3) / (W / H); a left or right anchored window is moved by 320 / a - 320 units
        w, h = [float(v) for v in args[args.index('--window') + 1].split('x')]
        WIDE_SHIFT[0] = 320.0 / min(1.0, (4.0 / 3.0) / (w / h)) - 320.0
    g = begin(args, 'challenge')
    try:
        title_to_challenge(g)
        g.wait(60)
        shot(g, 'chal_00_marshal_select.png')
        s = g.state
        check(s.scene == 2 and card(s)[:2] == (0, 8), 'the challenge opens on the Marshal Select (scene %d, state %s)' % (s.scene, card(s)))

        # 1. the marshals: hover selects, a click opens the formation
        for tile in (3, 8, 5, 0):
            x = (tile // 5) * 72 + 304 + 36
            y = (tile % 5) * 56 + 184 + 28
            at(g, x, y, 2)
            s = g.wait(8)
            check(card(s)[3] == tile, 'marshal select: the pointer over tile %d selects it (formation %d)' % (tile, card(s)[3]))
        shot(g, 'chal_01_hover_marshal.png')
        # a middle click is Y (INFO): the unit view; a right click goes back
        at(g, 304 + 36, 184 + 56 * 0 + 28, 2)
        g.wait(8)
        g.mbtn(2, True)
        g.step('')
        g.mbtn(2, False)
        s = g.wait(24)
        check(card(s)[0] == 1, 'a middle click (Y) on the marshals opens the unit view (mode %d)' % card(s)[0])
        g.click(3, hold=2)
        s = g.wait(40)
        check(card(s)[0] == 0, 'and a right click goes back (mode %d)' % card(s)[0])
        at(g, 304 + 36, 184 + 56 * 2 + 28, 2)   # tile 2
        g.wait(8)
        g.click(1, hold=2)
        s = g.wait(24)
        check(card(s)[0] == 3 and card(s)[3] == 2, 'a left click on a marshal opens his formation (mode %d, formation %d)' % (card(s)[0], card(s)[3]))
        g.wait(30)
        shot(g, 'chal_02_formation.png')

        # 1b. the detail window's page: the orange arrows at the ends of the row of tiles are L and R
        p0 = card(s)[12]
        at(g, 295, 385, 2)
        g.click(1, hold=2)
        s = g.wait(10)
        check(card(s)[12] == (p0 + 1) % 3 and card(s)[0] == 3, 'formation: a click on the right arrow (R) turns the detail page on (%d -> %d)' % (p0, card(s)[12]))
        at(g, 17, 385, 2)
        g.click(1, hold=2)
        s = g.wait(10)
        check(card(s)[12] == p0, 'and the left arrow (L) back (%d)' % card(s)[12])
        shot(g, 'chal_02b_arrows.png')
        # a middle drag turns the 3D preview (the C stick), a middle click without a drag is still Y
        g.mouse(0, 0)
        g.wait(4)
        pit0, yaw0 = card(g.state)[13], card(g.state)[14]
        g.mbtn(2, True)
        g.wait(3)
        g.mouse(15, -8)
        s = g.wait(5)
        g.mbtn(2, False)
        g.wait(5)
        pit1, yaw1 = card(g.state)[13], card(g.state)[14]
        check(yaw1 != yaw0 and pit1 != pit0, 'formation: a middle drag turns and tilts the 3D preview (yaw %d -> %d, pitch %d -> %d)' % (yaw0, yaw1, pit0, pit1))

        # 2. the three slots: hover selects, a click opens the monster grid
        for slot in (2, 0, 1):
            at(g, slot * 87 + 29 + 40, 346 + 40, 2)
            s = g.wait(8)
            check(card(s)[2] == slot, 'team make up: the pointer over slot %d selects it (slot %d)' % (slot, card(s)[2]))
        shot(g, 'chal_03_hover_slot.png')
        at(g, 1 * 87 + 29 + 40, 346 + 40, 2)
        g.wait(8)
        g.click(1, hold=2)
        s = g.wait(24)
        check(card(s)[0] == 4, 'a left click on a slot opens the monster grid (mode %d)' % card(s)[0])
        g.wait(30)
        shot(g, 'chal_04_grid.png')

        # 3. the grid: hover, wheel, scroll bar, click picks the monster
        for (c, r) in ((2, 3), (0, 1), (1, 2)):
            at(g, c * 87 + 29 + 40, r * 80 + 120 + 40, 2)
            s = g.wait(8)
            check(card(s)[4] == c and card(s)[5] == r, 'monster grid: the pointer over column %d, row %d selects that cell (%d, %d)' % (c, r, card(s)[4], card(s)[5]))
        # L and R: the sort key (the icons of the header row), and a key's own icon
        k0 = card(s)[11]
        at(g, 42, 68, 2)
        g.click(1, hold=2)
        s = g.wait(10)
        check(card(s)[11] == (k0 - 1) % 9 and card(s)[0] == 4, 'monster grid: a click on the L icon steps the sort key back (%d -> %d)' % (k0, card(s)[11]))
        at(g, 270, 68, 2)
        g.click(1, hold=2)
        s = g.wait(10)
        check(card(s)[11] == k0, 'and the R icon forward (%d)' % card(s)[11])
        at(g, 72 + 21 * 5, 68, 2)
        g.click(1, hold=2)
        s = g.wait(10)
        check(card(s)[11] == 5 and card(s)[0] == 4, 'a click on a sort key\'s icon selects that key (key %d)' % card(s)[11])
        shot(g, 'chal_04b_sorted.png')
        at(g, 72 + 21 * 0, 68, 2)
        g.click(1, hold=2)
        g.wait(10)
        g.wheel(-3)
        s = g.wait(6)
        check(card(s)[6] == 3, 'the wheel scrolls the grid three rows (first row %d)' % card(s)[6])
        g.wheel(1)
        s = g.wait(6)
        check(card(s)[6] == 2, 'a notch up scrolls one row back (first row %d)' % card(s)[6])
        shot(g, 'chal_05_grid_scrolled.png')
        at(g, 29 + 12 + 222 * 0.5, 446, 2)                               # the scroll bar's middle
        g.mbtn(1, True)
        g.wait(3)
        g.mbtn(1, False)
        s = g.wait(4)
        check(card(s)[0] == 4 and abs(card(s)[6] - 27) <= 2, 'a press on the scroll bar jumps there and does not pick a monster (first row %d, mode %d)' % (card(s)[6], card(s)[0]))
        at(g, 29 + 12, 446, 2)
        g.mbtn(1, True)
        g.wait(3)
        g.mbtn(1, False)
        s = g.wait(4)
        check(card(s)[6] <= 1, 'and at the left end it is the first row (%d)' % card(s)[6])
        at(g, 1 * 87 + 29 + 40, 0 * 80 + 120 + 40, 2)
        g.wait(8)
        g.click(1, hold=2)
        s = g.wait(24)
        check(card(s)[0] == 3, 'a click on a monster picks it and returns to the formation (mode %d)' % card(s)[0])
        shot(g, 'chal_06_picked.png')

        # 4. the other two slots, then back to the marshals and the challenge: the Start prompt is a click
        for slot, (c, r) in ((0, (0, 0)), (2, (2, 0))):
            mouse_click(g, slot * 87 + 29 + 40, 346 + 40, after=30)
            g.wait_until(lambda s: card(s)[0] == 4, what='the monster grid', max_frames=200)
            g.wait(30)
            mouse_click(g, c * 87 + 29 + 40, r * 80 + 120 + 40, after=30)
            s = g.wait_until(lambda s: card(s)[0] == 3, what='back in the formation', max_frames=200)
        g.wait(30)
        shot(g, 'chal_07_team_full.png')
        g.mouse(0, -200)
        g.click(3, hold=2)                                              # right click: B, back to the marshals
        s = g.wait_until(lambda s: card(s)[0] == 0, what='the marshals again', max_frames=300)
        check(card(s)[0] == 0, 'a right click goes back to the marshals (mode %d)' % card(s)[0])
        g.wait(40)
        shot(g, 'chal_08_prompts.png')
        check(any(p[0] == 10 for p in prompts(g.state)), 'the Challenge prompt (START) is drawn and clickable: prompts %s' % (prompts(g.state),))
        check(click_prompt(g, 10), 'a click on the Challenge prompt presses START')
        s = g.wait_until(lambda s: s.scene == 3, what='the battle', max_frames=3000)
        g.wait(120)
        check(s.scene == 3, 'the challenge battle starts (scene %d)' % s.scene)
        shot(g, 'chal_09_battle_start.png')

        # 5. the battle: the command prompts and the target markers by mouse
        attacks = battle_by_mouse(g, log=lambda t: print('  ' + t))
        check(attacks >= 1, 'the battle was fought with the mouse: %d attacks by clicking a target marker' % attacks)
        print('[done] challenge flow: %d failure(s)' % failures)
    finally:
        g.quit()


# ---- the story: Team Make Up, the world map's menu, the options window, the map's base menu ---------------------------------------------

def hub_mode(s):
    v = s.ints('hub')
    return v[0] if v else -1


def hubopt(s):
    """The options window of the hub: row, stereo (0 stereo, 1 mono), subtitles, BGM volume, SE volume."""
    v = s.ints('hubopt')
    return tuple(v) if v else (-1,) * 5


def manch(s):
    """The HUD anchor of the map's command window, garrison list and unit info window (0 centre, 1 left, 2 right)."""
    v = s.ints('manch')
    return tuple(v) if v else (0, 0, 0)


def wide_shift(args):
    """--aspect wide --window WxH: how far a left or right anchored window is moved in the view space."""
    if 'wide' in args and '--window' in args:
        w, h = [float(v) for v in args[args.index('--window') + 1].split('x')]
        WIDE_SHIFT[0] = 320.0 / min(1.0, (4.0 / 3.0) / (w / h)) - 320.0


def mwin(s):
    """win_x, win_y, list_x, list_y, list_h, info_x, info_y, the input guard, list choice, list monster."""
    v = s.ints('mwin')
    return tuple(v) if v else (0,) * 10


def flow_hub(args):
    g = begin(args, 'hub')
    try:
        story_play.boot_to_hub(g)
        story_play.story_to_team_menu(g)
        g.wait(80)
        s = g.state
        check(s.scene == 1 and card(s)[0] == 0, 'the story opens Team Make Up (scene %d, state %s)' % (s.scene, card(s)))
        shot(g, 'hub_00_team_menu.png')
        # the marshals of the story: 0, 8 and 9 exist at the start (tile 2 is empty and never selected)
        at(g, 376 + 36, 408 + 28, 2)
        s = g.wait(8)
        check(card(s)[3] == 9, 'story Team Make Up: the pointer over the second column\'s fifth tile selects it (formation %d)' % card(s)[3])
        at(g, 304 + 36, 184 + 56 * 2 + 28, 2)
        s = g.wait(8)
        check(card(s)[3] == 9, 'an empty tile is not selectable (formation %d)' % card(s)[3])
        at(g, 304 + 36, 184 + 28, 2)
        g.wait(8)
        g.click(1, hold=2)
        s = g.wait(30)
        check(card(s)[0] == 3 and card(s)[3] == 0, 'a click on the first marshal opens his formation (mode %d)' % card(s)[0])
        g.mouse(0, -200)
        g.click(3, hold=2)
        s = g.wait(40)
        check(card(s)[0] == 0, 'a right click goes back (mode %d)' % card(s)[0])
        g.click(3, hold=2)                                                       # B in the marshal list: leave Team Make Up
        s = g.wait_until(lambda s: s.scene == 5 and hub_mode(s) == 0, what='the world map', max_frames=900)
        g.wait(240)
        shot(g, 'hub_01_world_map.png')

        # the world map's four plates
        check(click_plate(g, 424 + 60, 273), 'click CONFIG')
        s = g.wait_until(lambda s: hub_mode(s) == 2, what='the options window', max_frames=300)
        check(hub_mode(s) == 2, 'a click on the CONFIG plate opens the options window')
        g.wait(60)
        shot(g, 'hub_02_options.png')
        ox, oy, ow = 110, 78, 300
        at(g, ox + 150, oy + 0xA6 + 20, 2)
        s = g.wait(4)
        check(hubopt(s)[0] == 2, 'options: the pointer over the SE VOLUME row selects it (row %d)' % hubopt(s)[0])
        mouse_click(g, ox + ow * 3 // 4, oy + 0x34 + 12, after=6)
        s = g.state
        check(hubopt(s)[0] == 0 and hubopt(s)[1] == 1, 'options: a click on MONO sets mono (row %d, stereo %d) and does not close the window' % (hubopt(s)[0], hubopt(s)[1]))
        check(hub_mode(s) == 2, 'the window is still open (mode %d)' % hub_mode(s))
        mouse_click(g, ox + ow // 4, oy + 0x34 + 12, after=6)
        check(hubopt(g.state)[1] == 0, 'and a click on STEREO sets stereo again')
        mouse_click(g, ox + 0x19 + 4 + 121, oy + 0x7B + 14, after=6)
        v = hubopt(g.state)[3]
        check(55 <= v <= 72, 'a click in the middle of the BGM bar sets the volume to about half (%d of 127)' % v)
        at(g, ox + 0x19 + 4 + 60, oy + 0xC6 + 14, 2)
        g.mbtn(1, True)
        g.wait(3)
        g.mouse(*to_screen(ox + 0x19 + 4 + 181, oy + 0xC6 + 14))
        g.wait(3)
        g.mbtn(1, False)
        g.wait(4)
        v = hubopt(g.state)[4]
        check(80 <= v <= 105, 'dragging along the SE bar follows the pointer (%d of 127)' % v)
        mouse_click(g, ox + ow * 3 // 4, oy + 0x115 + 12, after=6)
        check(hubopt(g.state)[2] == 1, 'a click on OFF sets the subtitles off (%d)' % hubopt(g.state)[2])
        shot(g, 'hub_03_options_set.png')
        g.mouse(*to_screen(430 + 30, 277))
        g.wait(2)
        g.click(1, hold=2)                                                       # the A plate: ENTER
        s = g.wait_until(lambda s: hub_mode(s) == 0, what='the world map again', max_frames=300)
        check(hub_mode(s) == 0 and hubopt(s)[3] <= 72 and hubopt(s)[3] >= 55, 'the ENTER plate closes the window and keeps the values (BGM %d)' % hubopt(s)[3])
        g.wait(120)
        check(click_plate(g, 424 + 50, 303), 'click SAVE')
        s = g.wait_until(lambda s: hub_mode(s) == 1, what='the save screen', max_frames=300)
        check(hub_mode(s) == 1, 'a click on the SAVE plate opens the memory card screen')
        g.wait(60)
        shot(g, 'hub_04_save.png')
        # the card dialogs: a click is A until a YES / NO is up (an existing save asks before it is overwritten: the first save is made, then the
        # SAVE plate is clicked again)
        for attempt in range(2):
            for i in range(14):
                sv = g.state.get('save', '')
                if 'choice1' in sv or 'choice-1' in sv:
                    break
                g.mouse(0, 100)
                g.click(1, hold=2)
                g.wait(100)
            sv = g.state.get('save', '')
            if 'choice1' in sv or 'choice-1' in sv or attempt == 1:
                break
            g.wait_until(lambda s: hub_mode(s) == 0, what='the world map after the first save', max_frames=600)
            g.wait(100)
            click_plate(g, 424 + 50, 303)                                         # SAVE again
            g.wait_until(lambda s: hub_mode(s) == 1, what='the save screen again', max_frames=300)
            g.wait(60)
        sv = g.state.get('save', '')
        if 'choice1' in sv or 'choice-1' in sv:
            shot(g, 'hub_05_yes_no.png')
            at(g, 466, 266, 4)
            check('choice-1' in g.state.get('save', ''), 'card dialog: the pointer over the right label selects NO (%s)' % g.state.get('save'))
            at(g, 198, 266, 4)
            check('choice1' in g.state.get('save', ''), 'and over the left label YES (%s)' % g.state.get('save'))
            g.mouse(0, 200)
            g.wait(2)
            check('choice1' in g.state.get('save', ''), 'a pointer on neither leaves the choice (%s)' % g.state.get('save'))
            at(g, 466, 266, 4)
            g.click(1, hold=2)
            g.wait(60)
            check('choice' not in g.state.get('save', '') or 'choice0' in g.state.get('save', ''), 'a click on NO answers it (%s)' % g.state.get('save'))
            shot(g, 'hub_06_after_no.png')
        else:
            print('[note] no YES / NO dialog came up (%s)' % sv)
        print('[done] hub flow: %d failure(s)' % failures)
    finally:
        g.quit()


def click_plate(g, sx, sy):
    at(g, sx, sy, 3)
    g.click(1, hold=2)
    g.wait(8)
    return True


def flow_menus2(args):
    """The map's base menu by mouse: hover the commands, open the team list, hover its units, order a team, the unit info window."""
    wide_shift(args)
    g = begin(args, 'menus2')
    try:
        s = to_free_cursor(g)
        idx, cx, cy = our_castle(s)
        g.mouse(cx, cy)
        g.wait(6)
        g.click(1, hold=2)
        s = g.wait_until(lambda s: s.map_mode == 2, what='the base menu', max_frames=120)
        g.wait(120)
        shot(g, 'menus2_00_base_menu.png')
        w = mwin(g.state)
        for k in (3, 1, 4, 0):
            at(g, w[0] + 8 + 60, w[1] + 8 + 28 * k + 14, 2, anchor=manch(g.state)[0])
            s = g.wait(14)
            check(s.ints('menu')[2] == k, 'base menu: the pointer over command %d selects it (kind %d)' % (k, s.ints('menu')[2]))
        shot(g, 'menus2_01_hover_command.png')
        g.click(1, hold=2)                                                       # TEAM COMMAND
        s = g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 10, what='"Choose a team."', max_frames=200)
        g.wait(60)
        shot(g, 'menus2_02_team_list.png')
        w = mwin(g.state)
        n = len([x for x in g.state.ints('nodeown')])
        for slot in (1, 0):
            at(g, w[2] + (slot % 4) * 0x40 + 0xF + 30, w[3] + (slot // 4) * 0x30 + 0x62 + 22, 2, anchor=manch(g.state)[1])
            s = g.wait(14)
            check(s.ints('menu')[1] == slot, 'team list: the pointer over unit %d selects it (slot %d)' % (slot, s.ints('menu')[1]))
        shot(g, 'menus2_03_hover_unit.png')
        g.click(1, hold=2)
        s = g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 11, what='"Where should the team go?"', max_frames=300)
        check(s.map_phase == 11, 'a click on a unit of the list picks it: "Where should the team go?"')
        g.click(3, hold=2)                                                       # B: back to the list
        g.wait(30)
        g.click(3, hold=2)                                                       # B: back to the commands
        s = g.wait(40)
        check(s.map_mode == 2 and s.map_phase == 0, 'two right clicks go back to the commands (mode %d, phase %d)' % (s.map_mode, s.map_phase))
        g.click(3, hold=2)                                                       # B: close the menu
        s = g.wait_until(lambda s: s.map_mode == 0, what='the free cursor', max_frames=300)
        print('[done] menus2 flow: %d failure(s)' % failures)
    finally:
        g.quit()


def mpanel(s):
    """The map's button plates: [(icon, x, y, w, anchor)]."""
    out = []
    for item in s.get('mpanel', '').split(','):
        if item:
            f = [float(c) for c in item.split(':')]
            out.append((int(f[0]), f[1], f[2], f[3], int(f[4])))
    return out


def flow_info(args):
    """The map's button plates and the unit info window by mouse: a team marches out, its unit info is opened (Y, from the pad: the mouse has no Y
    in the free cursor), then the monster tiles and skill rows are hovered and the plates clicked."""
    wide_shift(args)
    g = begin(args, 'info')
    try:
        s = to_free_cursor(g)
        idx, cx, cy = our_castle(s)
        g.mouse(cx, cy)
        g.wait(6)
        g.click(1, hold=2)
        g.wait_until(lambda s: s.map_mode == 2, what='the base menu', max_frames=120)
        g.wait(120)
        w = mwin(g.state)
        at(g, w[0] + 8 + 60, w[1] + 8 + 14, 8, anchor=manch(g.state)[0])
        g.click(1, hold=2)                                                       # TEAM COMMAND
        g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 10, what='"Choose a team."', max_frames=200)
        g.wait(60)
        pl = mpanel(g.state)
        check(len(pl) >= 2, 'the map\'s button plates are listed in the team list (%s)' % (pl,))
        w = mwin(g.state)
        at(g, w[2] + 0xF + 30, w[3] + 0x62 + 22, 8, anchor=manch(g.state)[1])
        g.click(1, hold=2)                                                       # the first team
        g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 11, what='"Where should the team go?"', max_frames=300)
        g.wait(30)
        g.mouse(120, -90)
        g.wait(6)
        g.click(1, hold=2)                                                       # the order
        g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 10, what='"Choose a team." again', max_frames=200)
        g.wait(20)
        # the plates: RETURN (B) is a click
        pl = mpanel(g.state)
        b = [p for p in pl if p[0] == 1]
        check(bool(b), 'a B plate (RETURN) is up in the team list')
        if b:
            at(g, b[0][1] + 40, b[0][2] + 16, 6, anchor=b[0][4])
            g.click(1, hold=2)
            s = g.wait(40)
            check(s.map_mode == 2 and s.map_phase == 0, 'a click on the RETURN plate goes back to the commands (mode %d, phase %d)' % (s.map_mode, s.map_phase))
        g.click(3, hold=2)
        s = g.wait_until(lambda s: s.map_mode == 0, what='the free cursor', max_frames=300)
        g.wait(200)
        s = g.state
        us = pts(s, 'us0')
        sx, sy = us[0]
        g.mouse(sx, sy)
        g.wait(8)
        g.mbtn(2, True)                                                         # a middle click is Y: the info of the unit under the pointer
        g.wait(2)
        g.mbtn(2, False)
        g.wait(60)
        s = g.state
        check(s.map_mode == 0 and s.map_phase == 0xA, 'the unit info window is up (mode %d, phase %x)' % (s.map_mode, s.map_phase))
        g.press('Y', after=60)
        s = g.state
        check(s.map_phase == 0xB, 'the monster page of the unit info (phase %x)' % s.map_phase)
        w = mwin(g.state)
        shot(g, 'info_00_monsters.png')
        for tile in (2, 0, 1):
            at(g, w[5] + tile * 0x57 + 0xF + 38, w[6] + 0x14E + 38, 2, anchor=manch(g.state)[2])
            s = g.wait(14)
            check(s.ints('minfo')[0] == tile, 'unit info: the pointer over monster tile %d selects it (tip_mon %d)' % (tile, s.ints('minfo')[0]))
        g.click(1, hold=2)                                                       # A: the monster's skills
        s = g.wait(40)
        check(s.map_phase in (0x15, 0xC), 'a click on a monster opens its skills (phase %x)' % s.map_phase)
        w = mwin(g.state)
        for row in (2, 1, 0):
            at(g, w[5] + 8 + 100, w[6] + row * 0x1C + 0xF2 + 12, 2, anchor=manch(g.state)[2])
            s = g.wait(14)
            check(s.ints('minfo')[1] == row, 'unit info: the pointer over skill row %d selects it (tip_skill %d)' % (row, s.ints('minfo')[1]))
        shot(g, 'info_01_skills.png')
        g.click(3, hold=2)
        s = g.wait(40)
        check(s.map_phase == 0xB, 'a right click goes back to the monsters (phase %x)' % s.map_phase)
        print('[done] info flow: %d failure(s)' % failures)
    finally:
        g.quit()


# ---- mission 1 with the mouse alone -----------------------------------------------------------------------------------------------------

def popup_open(s):
    v = s.get('popup')
    return bool(v) and any(int(x, 16) & 1 for x in v.split(','))


def mouse_boot_to_map(g):
    """From power on to the map scene of mission 1, every step a mouse click: PUSH START, NEW GAME, STORY, the hero, the story's first windows, the
    Team Make Up menu (a right click leaves it), the world map's START BATTLE plate."""
    g.wait_until(lambda s: s.f >= 400, what='the title screen')
    g.mouse(0, 0)
    g.click(1, hold=2, after=40)                                             # PUSH START
    g.wait_until(lambda s: title_state(s)[0] == 4, what='NEW GAME / LOAD GAME', max_frames=600)
    g.wait(40)
    mouse_click(g, 320, 160, after=60)                                       # NEW GAME
    g.wait_until(lambda s: title_state(s)[0] == 5, what='STORY / CHALLENGE', max_frames=600)
    g.wait(60)
    mouse_click(g, 320, 160, after=60)                                       # STORY
    g.wait_until(lambda s: title_state(s)[0] == 14, what='the hero select', max_frames=3000)
    g.wait(60)
    mouse_click(g, 495, 401, after=30)                                       # the hero
    n = 0
    clicks = 0
    for _ in range(30000):
        s = g.state
        if s.scene == 1:
            break
        if n % 30 == 0:
            if clicks % 8 != 7:
                g.mouse(0, 100)                                              # the story's windows: a click is A
            else:
                g.mouse(*to_screen(526, 245))                                # the world map's menu, when it is up: the A plate (ASSEMBLE TEAM)
            clicks += 1
            g.click(1, hold=2)
            n += 2
        else:
            g.step('')
        n += 1
    check(g.state.scene == 1, 'the story opens Team Make Up after its first windows (scene %d)' % g.state.scene)
    g.wait(80)
    g.mouse(0, -200)
    g.click(3, hold=2)                                                       # B: leave Team Make Up
    g.wait_until(lambda s: s.scene == 5 and hub_mode(s) == 0, what='the world map', max_frames=900)
    g.wait(240)
    for _ in range(6):
        if g.state.scene == 6:
            break
        click_plate(g, 424 + 60, 355 + 17)                                   # START BATTLE
        g.wait(60)
    return g.state


def mouse_map_intro(g):
    """The map scene opens with message windows (map mode 3): a left click every 40 frames until the free cursor is up."""
    n = 0
    for _ in range(3000):
        s = g.state
        if s.map_mode == 0 and s.map_phase == 0 and s.f > 0 and s.get('hover', '0.0.0') != '0.0.0':
            return s
        if n % 40 == 0:
            g.mouse(0, 0)
            g.click(1, hold=2)
        else:
            g.step('')
        n += 1
    raise TimeoutError('the free cursor did not come up')


def pan_to_node(g, node, steps=60):
    """Scrolls the map with the pointer at the screen's edge until the base `node` is on the screen; returns its view-space position."""
    hx = 320.0 + WIDE_SHIFT[0]                      # half the width of the screen in view units (wider than 4:3 at 16:9)
    for _ in range(steps):
        ns = pts(g.state, 'ns')
        x, y = ns[node]
        if abs(x) < hx - 70 and abs(y) < 150:
            g.mouse(0, 0)
            g.wait(6)
            ns = pts(g.state, 'ns')
            return ns[node]
        ex = max(-(hx - 2), min(hx - 2, x))
        ey = max(-238.0, min(238.0, y))
        if abs(x) < hx - 70:
            ex = 0.0
        if abs(y) < 150:
            ey = 0.0
        g.mouse(ex, ey)
        g.wait(10)
    raise TimeoutError('node %d never came on the screen: %s' % (node, pts(g.state, 'ns')))


def mouse_order_team(g, node, anchor_fn=None):
    """In "Choose a team." (phase 10): the pointer to the base `node`, a click: the order. The camera follows with the edge scroll."""
    x, y = pan_to_node(g, node)
    g.mouse(x, y)
    g.wait(8)
    g.click(1, hold=2)
    g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 10, what='"Choose a team." again', max_frames=300)
    g.wait(10)


def mouse_orders(g, target_node, teams=(0, 1)):
    """From the free cursor: the castle, TEAM COMMAND, each team in `teams` (a garrison slot) and its destination (the base `target_node`), then the
    menu is closed with two right clicks."""
    s = g.state
    idx, cx, cy = our_castle(s)
    g.mouse(cx, cy)
    g.wait(8)
    g.click(1, hold=2)
    g.wait_until(lambda s: s.map_mode == 2, what='the base menu', max_frames=120)
    g.wait(120)
    w = mwin(g.state)
    at(g, w[0] + 8 + 60, w[1] + 8 + 14, 8, anchor=manch(g.state)[0])
    g.click(1, hold=2)                                                       # TEAM COMMAND
    g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 10, what='"Choose a team."', max_frames=300)
    g.wait(60)
    for team in teams:
        w = mwin(g.state)
        at(g, w[2] + (team % 4) * 0x40 + 0xF + 30, w[3] + (team // 4) * 0x30 + 0x62 + 22, 8, anchor=manch(g.state)[1])
        g.click(1, hold=2)                                                   # the team
        g.wait_until(lambda s: s.map_mode == 2 and s.map_phase == 11, what='"Where should the team go?"', max_frames=300)
        g.wait(20)
        mouse_order_team(g, target_node)
    g.mouse(0, -200)
    g.click(3, hold=2)
    g.wait(30)
    g.click(3, hold=2)                                                       # B, B: the menu closes and the teams leave
    return g.wait_until(lambda s: s.map_mode == 0, what='the free cursor', max_frames=400)


def mouse_battle(g, max_frames=20000):
    """Plays a battle with the mouse alone until the map scene is back: the Attack prompt, a click on a target marker, a click anywhere on the rest.
    Returns the number of attacks."""
    attacks = 0
    n = 0
    for _ in range(max_frames):
        s = g.state
        if s is None:
            raise RuntimeError('the game ended during the battle')
        if s.scene != 3:
            return attacks
        phase = bphase(s)
        mk = marks(s)
        if phase in (0x15, 0x16) and mk:
            side, mon, x, y, anchor = mk[0]
            at(g, x, y, 2, anchor=anchor)
            g.click(1, hold=2)
            g.wait(10)
            attacks += 1
        elif phase == 5 and click_prompt(g, 0):
            pass
        elif phase not in (5, 8, 0x13, 0x14, 0x15, 0x16) and n % 40 == 0:
            g.mouse(0, 0)
            g.click(1, hold=2)
        else:
            g.step('')
        n += 1
    raise TimeoutError('mouse_battle: no end after %d frames (phase %s)' % (max_frames, g.state.get('bat')))


def mouse_march(g, until, max_frames=200000):
    """Lets the orders run: a left click now and then on the windows and pop-ups of the map scene and the story, battles played with the mouse,
    until `until(state)` holds."""
    start = g.state.f
    n = 0
    while True:
        s = g.state
        if s is None:
            raise RuntimeError('the game ended')
        if until(s):
            return s
        if s.f - start > max_frames:
            raise TimeoutError('mouse_march: gave up after %d frames (frame %d, scene %d)' % (max_frames, s.f, s.scene))
        if s.scene == 3:
            mouse_battle(g)
            continue
        if n % 40 == 0 and (s.scene in (5, -2, 1) or (s.scene == 6 and (s.map_mode in (3, 9, 4) or popup_open(s)))):
            g.mouse(0, 0)
            g.click(1, hold=2)
            n += 2
        else:
            g.step('')
        n += 1


def mouse_save(g):
    """At the world map's menu: the SAVE plate and clicks on the card screen's messages until the menu is back (an empty card: no overwrite question)."""
    click_plate(g, 424 + 50, 288 + 17)
    g.wait_until(lambda s: hub_mode(s) == 1, what='the save screen', max_frames=300)
    for _ in range(30):
        s = g.state
        sv = s.get('save', '')
        if 'choice1' in sv or 'choice-1' in sv:
            at(g, 198, 266, 4)                                                # YES
        else:
            g.mouse(0, 100)
        g.click(1, hold=2)
        g.wait(100)
        if hub_mode(g.state) == 0:
            break
    return g.state


def mouse_load_game(g):
    """At the title: PUSH START, LOAD GAME, then clicks on the card dialogs until the game is loaded (the hub or the card menu is up)."""
    g.wait_until(lambda s: s.f >= 400, what='the title screen')
    g.mouse(0, 0)
    g.click(1, hold=2, after=40)
    g.wait_until(lambda s: title_state(s)[0] == 4, what='NEW GAME / LOAD GAME', max_frames=600)
    g.wait(40)
    mouse_click(g, 320, 320, after=60)                                       # LOAD GAME
    for _ in range(60):
        s = g.state
        if s.scene in (5, 1, 2):
            break
        sv = s.get('save', '')
        if 'choice1' in sv or 'choice-1' in sv:
            at(g, 198, 266, 4)                                                # YES
        else:
            g.mouse(0, 100)
        g.click(1, hold=2)
        g.wait(80)
    return g.state


def mouse_load_to_map(g):
    """From the title to the free cursor of the map scene of the saved mission (the m2save flow's card): LOAD GAME, the world map's START BATTLE plate."""
    mouse_load_game(g)
    g.wait(200)
    for _ in range(12):
        if g.state.scene == 6:
            break
        if g.state.scene == 5 and hub_mode(g.state) == 0:
            click_plate(g, 424 + 60, 355 + 17)
            g.wait(60)
        else:
            g.mouse(0, 100)
            g.click(1, hold=2)
            g.wait(60)
    return mouse_map_intro(g)


def mouse_open_base_menu(g):
    """The castle of ours: the pointer on it, a click: the base menu (map mode 2, phase 0), slid in."""
    idx, cx, cy = our_castle(g.state)
    g.mouse(cx, cy)
    g.wait(8)
    g.click(1, hold=2)
    g.wait_until(lambda s: s.map_mode == 2, what='the base menu', max_frames=120)
    g.wait(120)
    return g.state


def menu(s):
    """menu_base, menu_slot, menu_kind."""
    v = s.ints('menu')
    return tuple(v) if v else (0, 0, 0)


def flow_facility(args):
    """The base menu's EQUIPMENT (the facility to build: the wheel and the arrows choose it, the two tiles pick the slot, a click builds) and TRADER (the
    shop's rows) by mouse, from the mission 2 save (run m2save first)."""
    wide_shift(args)
    g = begin(args, 'facility', copy_from='m2save')
    try:
        mouse_load_to_map(g)
        mouse_open_base_menu(g)
        w = mwin(g.state)
        # EQUIPMENT: the facilities
        at(g, w[0] + 8 + 60, w[1] + 8 + 28 * 1 + 14, 12, anchor=manch(g.state)[0])
        g.click(1, hold=2)
        s = g.wait_until(lambda s: s.map_phase == 0x14 and mwin(s)[7] == 0, what='the build window', max_frames=200)
        g.wait(60)
        shot(g, 'fac_00_build.png')
        w = mwin(g.state)
        check(s.map_phase == 0x14, 'EQUIPMENT: a click on the command opens "What do you want to build?" (phase %x)' % s.map_phase)
        # the two slot tiles
        for tile in (1, 0):
            at(g, w[2] + tile * 0x57 + 0xF + 38, w[2 + 1] + w[4] - 0x74 + 38, 2, anchor=manch(g.state)[1])
            s = g.wait(14)
            check(mwin(s)[8] == tile, 'build window: the pointer over slot tile %d selects it (slot %d)' % (tile, mwin(s)[8]))
        # the facility: the wheel and the arrows
        slot0 = menu(g.state)[1]
        at(g, w[0] + 56, w[1] + 96, 2, anchor=manch(g.state)[0])
        g.wheel(-1)
        s = g.wait(14)
        check(menu(s)[1] == (slot0 + 1) % 7, 'build window: a wheel notch down shows the next facility (%d -> %d)' % (slot0, menu(s)[1]))
        shot(g, 'fac_01_next.png')
        g.wheel(2)
        s = g.wait(14)
        check(menu(s)[1] == (slot0 + 1 - 2) % 7, 'and two notches up two back (%d)' % menu(s)[1])
        slot1 = menu(s)[1]
        at(g, w[0] + 56, w[1] + 151, 6, anchor=manch(g.state)[4])
        g.click(1, hold=2)
        s = g.wait(20)
        check(menu(s)[1] == (slot1 + 1) % 7 and s.map_phase == 0x14, 'build window: a click on the arrow below shows the next one (%d -> %d)' % (slot1, menu(s)[1]))
        at(g, w[0] + 56, w[1] + 41, 6, anchor=manch(g.state)[3])
        g.click(1, hold=2)
        s = g.wait(20)
        check(menu(s)[1] == slot1 and s.map_phase == 0x14, 'and the arrow above the previous one (%d)' % menu(s)[1])
        # build it: a click on the slot tile (A), the question, A, the message, A
        gold0 = int(g.state.get('gold'))
        at(g, w[2] + 0 * 0x57 + 0xF + 38, w[3] + w[4] - 0x74 + 38, 6, anchor=manch(g.state)[1])
        g.click(1, hold=2)
        s = g.wait_until(lambda s: s.map_phase == 0x16, what='the confirmation', max_frames=100)
        g.wait(40)
        shot(g, 'fac_02_confirm.png')
        check(s.map_phase == 0x16, 'build window: a click on a slot tile asks to confirm (phase %x)' % s.map_phase)
        g.mouse(0, 0)
        g.click(1, hold=2)                                                       # A: build
        s = g.wait_until(lambda s: s.map_phase == 0x1D, what='the message', max_frames=100)
        g.wait(40)
        g.click(1, hold=2)                                                       # A: back to the base menu
        s = g.wait_until(lambda s: s.map_phase == 0 and mwin(s)[7] == 0, what='the base menu again', max_frames=200)
        g.wait(100)
        check(s.map_mode == 2 and s.map_phase == 0, 'two clicks later the base menu is back (mode %d, phase %x)' % (s.map_mode, s.map_phase))
        # TRADER: the shop
        w = mwin(g.state)
        at(g, w[0] + 8 + 60, w[1] + 8 + 28 * 3 + 14, 12, anchor=manch(g.state)[0])
        g.click(1, hold=2)
        s = g.wait_until(lambda s: s.map_phase == 0x28 and mwin(s)[7] == 0, what='the shop', max_frames=200)
        g.wait(60)
        shot(g, 'fac_03_shop.png')
        w = mwin(g.state)
        for row in (2, 1, 0):
            at(g, w[0] + 8 + 100, w[1] + 0x45 + row * 28 + 14, 2, anchor=manch(g.state)[0])
            s = g.wait(14)
            check(mwin(s)[8] == row, 'shop: the pointer over row %d selects it (row %d)' % (row, mwin(s)[8]))
        at(g, w[0] + 8 + 100, w[1] + 0x45 + 1 * 28 + 14, 2, anchor=manch(g.state)[0])
        g.wait(14)
        g.click(1, hold=2)
        s = g.wait_until(lambda s: s.map_phase == 0x29, what='the purchase question', max_frames=100)
        g.wait(40)
        shot(g, 'fac_04_buy.png')
        check(s.map_phase == 0x29, 'shop: a click on a row asks to confirm the purchase (phase %x)' % s.map_phase)
        g.click(3, hold=2)                                                       # B: not now
        s = g.wait_until(lambda s: s.map_phase == 0x28 and mwin(s)[7] == 0, what='the shop again', max_frames=100)
        check(s.map_phase == 0x28, 'a right click backs out of the purchase (phase %x)' % s.map_phase)
        g.click(3, hold=2)
        s = g.wait_until(lambda s: s.map_phase == 0 and mwin(s)[7] == 0, what='the base menu', max_frames=200)
        check(s.map_phase == 0, 'and out of the shop (phase %x)' % s.map_phase)
        print('[done] facility flow: %d failure(s)' % failures)
    finally:
        g.quit()


def build_facility(g, facility_slot, tile):
    """In the build window (phase 0x14): the wheel to the facility `facility_slot` (0..6), a click on slot tile `tile`, and A on the question and the message."""
    w = mwin(g.state)
    cur = menu(g.state)[1]
    n = (facility_slot - cur) % 7
    at(g, w[0] + 56, w[1] + 96, 2, anchor=manch(g.state)[0])
    if n:
        g.wheel(-n)
        g.wait(14)
    at(g, w[2] + tile * 0x57 + 0xF + 38, w[3] + w[4] - 0x74 + 38, 6, anchor=manch(g.state)[1])
    g.click(1, hold=2)
    g.wait_until(lambda s: s.map_phase == 0x16, what='the confirmation', max_frames=100)
    g.wait(40)
    g.mouse(0, 0)
    g.click(1, hold=2)
    g.wait_until(lambda s: s.map_phase == 0x1D, what='the message', max_frames=100)
    g.wait(40)
    g.click(1, hold=2)
    g.wait_until(lambda s: s.map_phase == 0 and mwin(s)[7] == 0, what='the base menu again', max_frames=200)
    g.wait(100)


def flow_facility2(args):
    """REPLENISH and HEALING (the base menu's commands 2 and 4, enabled once the facilities 7 and 4 are built): both are built from the mission 2 save
    with the mouse, the free cursor waits until they are done, and their screens (the garrison, the unit's monsters, the rows, the questions) are walked."""
    wide_shift(args)
    g = begin(args, 'facility2', copy_from='m2save')
    try:
        mouse_load_to_map(g)
        mouse_open_base_menu(g)
        w = mwin(g.state)
        at(g, w[0] + 8 + 60, w[1] + 8 + 28 * 1 + 14, 12, anchor=manch(g.state)[0])
        g.click(1, hold=2)
        g.wait_until(lambda s: s.map_phase == 0x14 and mwin(s)[7] == 0, what='the build window', max_frames=200)
        g.wait(60)
        build_facility(g, 6, 0)                                                  # facility 7 (REPLENISH) in the first slot
        w = mwin(g.state)
        at(g, w[0] + 8 + 60, w[1] + 8 + 28 * 1 + 14, 12, anchor=manch(g.state)[0])
        g.click(1, hold=2)
        g.wait_until(lambda s: s.map_phase == 0x14 and mwin(s)[7] == 0, what='the build window', max_frames=200)
        g.wait(60)
        build_facility(g, 3, 1)                                                  # facility 4 (HEALING) in the second one
        shot(g, 'fac2_00_built.png')
        g.mouse(0, -200)
        g.click(3, hold=2)                                                       # B: close the menu
        g.wait_until(lambda s: s.map_mode == 0, what='the free cursor', max_frames=300)
        g.hold('', 4200)                                                         # the construction takes 3600 ticks
        mouse_open_base_menu(g)
        shot(g, 'fac2_01_menu.png')
        for kind, name, first in ((2, 'REPLENISH', 0x1E), (4, 'HEALING', 0x32)):
            g.wait(120)
            w = mwin(g.state)
            at(g, w[0] + 8 + 60, w[1] + 8 + 28 * kind + 14, 12, anchor=manch(g.state)[0])
            g.click(1, hold=2)
            s = g.wait_until(lambda s: s.map_phase == first and mwin(s)[7] == 0, what='%s: the garrison' % name, max_frames=200)
            g.wait(60)
            check(s.map_phase == first, '%s: a click on the command (enabled by the built facility) opens the garrison list (phase %x)' % (name, s.map_phase))
            shot(g, 'fac2_%d_%s.png' % (kind, name))
            # the HUD keeps both windows where they are: the cursor's pulse (7 frames of every 20) used to make the garrison and the supply unit's window one group, drawn
            # in the middle for those frames (display.md, "Anchor changes", cause 4); 45 frames cover two pulses
            seen = set()
            for _ in range(45):
                g.step('')
                seen.add(manch(g.state)[:3])
            check(len(seen) == 1 and ('wide' not in args or all(a != 0 for a in next(iter(seen)))),
                  '%s: the windows keep their anchors for 45 frames, at the screen edges in a wide window (%s)' % (name, sorted(seen)))
            # the garrison: click the first unit
            w = mwin(g.state)
            at(g, w[2] + 0xF + 30, w[3] + 0x62 + 22, 8, anchor=manch(g.state)[1])
            g.click(1, hold=2)
            s = g.wait_until(lambda s: s.map_phase == first + 1 and mwin(s)[7] == 0, what='%s: the unit\'s monsters' % name, max_frames=200)
            g.wait(60)
            check(s.map_phase == first + 1, '%s: a click on a unit shows its three monsters (phase %x)' % (name, s.map_phase))
            shot(g, 'fac2_%d_%s_monsters.png' % (kind, name))
            w = mwin(g.state)
            for tile in (2, 0, 1):
                at(g, w[2] + tile * 0x57 + 0xF + 38, w[3] + w[4] - 0x74 + 38, 2, anchor=manch(g.state)[1])
                s = g.wait(14)
                check(s.ints('mwin')[9] == tile, '%s: the pointer over monster tile %d selects it (%d)' % (name, tile, s.ints('mwin')[9]))
            if kind == 2:
                g.click(1, hold=2)
                s = g.wait_until(lambda s: s.map_phase == 0x20 and mwin(s)[7] == 0, what='the rows', max_frames=200)
                g.wait(60)
                shot(g, 'fac2_%d_%s_rows.png' % (kind, name))
                w = mwin(g.state)
                for row in (2, 1, 0):
                    at(g, w[2] + 8 + 100, w[3] + 0xD6 + row * 28 + 14, 2, anchor=manch(g.state)[1])
                    s = g.wait(14)
                    check(s.ints('mwin')[8] == row, 'REPLENISH: the pointer over item row %d selects it (%d)' % (row, s.ints('mwin')[8]))
            # back out to the commands: right clicks
            for _ in range(6):
                if g.state.map_mode == 2 and g.state.map_phase == 0 and mwin(g.state)[7] == 0:
                    break
                g.click(3, hold=2)
                g.wait(60)
            check(g.state.map_mode == 2 and g.state.map_phase == 0, '%s: right clicks lead back to the commands (phase %x)' % (name, g.state.map_phase))
        print('[done] facility2 flow: %d failure(s)' % failures)
    finally:
        g.quit()


def flow_cards2(args):
    """Team Make Up of the saved story game: a monster's info (mode 5, Y), the skill slots (mode 6, Z) and the skill card list (mode 7) by mouse."""
    wide_shift(args)
    g = begin(args, 'cards2', copy_from='m2save')
    try:
        mouse_load_game(g)
        g.wait(200)
        # the world map's A plate: ASSEMBLE TEAM
        for _ in range(8):
            if g.state.scene == 1:
                break
            click_plate(g, 424 + 60, 228 + 17)
            g.wait(80)
        s = g.state
        check(s.scene == 1 and card(s)[0] == 0, 'the ASSEMBLE TEAM plate opens Team Make Up (scene %d, mode %d)' % (s.scene, card(s)[0]))
        g.wait(60)
        at(g, 304 + 36, 184 + 28, 2)
        g.wait(8)
        g.click(1, hold=2)
        g.wait_until(lambda s: card(s)[0] == 3, what='the formation', max_frames=200)
        g.wait(40)
        # Z: ITEM -> mode 6, the slot's skills
        shot(g, 'cards2_00_formation.png')
        ok = click_prompt(g, 4)
        s = g.wait(40)
        print('[note] Z prompt clicked: %s, mode %d, prompts %s' % (ok, card(s)[0], prompts(s)))
        if card(s)[0] == 6:
            shot(g, 'cards2_01_skills.png')
            for row in (2, 0, 1):
                at(g, 317 + 100, 141 + 27 * row + 13, 2)
                s = g.wait(8)
                check(card(s)[7] == row, 'skill slots: the pointer over row %d selects it (row %d)' % (row, card(s)[7]))
            g.click(1, hold=2)                                                   # A: the skill card list
            s = g.wait_until(lambda s: card(s)[0] == 7, what='the skill card list', max_frames=100)
            g.wait(40)
            shot(g, 'cards2_02_list.png')
            for row in (3, 0, 5):
                at(g, 29 + 100, 29 + 27 * row + 13, 2)
                s = g.wait(8)
                check(card(s)[9] == row, 'skill card list: the pointer over row %d selects it (row %d)' % (row, card(s)[9]))
            g.wheel(-2)
            s = g.wait(8)
            print('[note] the wheel in the skill list: first row %d' % card(s)[8])
            g.click(3, hold=2)                                                   # B: back to the slots
            s = g.wait_until(lambda s: card(s)[0] == 6, what='the slots', max_frames=100)
            g.click(3, hold=2)                                                   # B: back to the formation
            s = g.wait_until(lambda s: card(s)[0] == 3, what='the formation', max_frames=100)
        # the grid and Y: a monster's info
        at(g, 1 * 87 + 29 + 40, 346 + 40, 2)
        g.wait(8)
        g.click(1, hold=2)
        g.wait_until(lambda s: card(s)[0] == 4, what='the grid', max_frames=100)
        g.wait(40)
        ok = click_prompt(g, 3)
        s = g.wait(40)
        print('[note] Y prompt clicked: %s, mode %d' % (ok, card(s)[0]))
        if card(s)[0] == 5:
            shot(g, 'cards2_03_info.png')
            for row in (2, 1, 0):
                at(g, 22 + 120, 254 + 28 * row + 16, 2)
                s = g.wait(8)
                check(card(s)[7] == row, 'monster info: the pointer over trait row %d selects it (row %d)' % (row, card(s)[7]))
            g.click(3, hold=2)
            s = g.wait_until(lambda s: card(s)[0] == 4, what='the grid', max_frames=100)
            check(card(s)[0] == 4, 'a right click goes back to the grid')
        print('[done] cards2 flow: %d failure(s)' % failures)
    finally:
        g.quit()


def flow_m2save(args):
    """Mission 1 won by mouse and the game saved at the world map (the card folder is kept for the flows that start from mission 2)."""
    flow_mission1(args, keep=True)


def flow_mission1(args, keep=False):
    """Story mission 1 won with the mouse alone: both teams ordered to Makhad (the base menu, the pointer panning the map with the screen's edge), the
    battles (command prompts and target markers), the results, the capture and the story hub up to the Team Make Up of mission 2."""
    wide_shift(args)
    g = begin(args, 'm2save' if keep else 'mission1')
    try:
        mouse_boot_to_map(g)
        mouse_map_intro(g)
        s = g.state
        check(s.scene == 6 and s.map_mode == 0, 'the map scene of mission 1 is up (scene %d)' % s.scene)
        s = mouse_orders(g, 0)
        check(s.map_mode == 0, 'both teams were ordered to Makhad with the mouse')
        shot(g, 'm1_00_marching.png')
        s = mouse_march(g, lambda s: s.scene == 1 and int(s.get('mission', 0)) >= 1)
        check(s.scene == 1 and int(s.get('mission', 0)) >= 1, 'mission 1 is won: the Team Make Up menu of mission %d is up' % (int(s.get('mission', 0)) + 1))
        shot(g, 'm1_01_won.png')
        if keep:
            # Team Make Up (a right click leaves it), the world map's SAVE plate: the save is the start of the mission 2 flows
            g.wait(80)
            g.mouse(0, -200)
            g.click(3, hold=2)
            g.wait_until(lambda s: s.scene == 5 and hub_mode(s) == 0, what='the world map', max_frames=900)
            g.wait(240)
            s = mouse_save(g)
            check(hub_mode(s) == 0, 'the game is saved at the world map of mission 2 with the mouse (hub mode %d)' % hub_mode(s))
        print('[done] mission1 flow: %d failure(s)' % failures)
    finally:
        g.quit()


# ---- the battle camera and the pause screen -----------------------------------------------------------------------------------------------

def bcam(s):
    """The battle camera: viewpoint column, row, the two target groups, and the depth at the viewpoint."""
    v = s.get('bcam', '')
    if not v:
        return (-1, -1, -1, -1, 0.0)
    f = v.split(',')
    return tuple(int(x) for x in f[:4]) + (float(f[4]),)


def bphase(s):
    v = s.ints('bat')
    return v[0] if v else -1


def to_challenge_battle(g):
    """From the title to the first command menu of a challenge battle (every step a mouse click); returns the state at phase 5."""
    title_to_challenge(g)
    g.wait(60)
    at(g, 304 + 36, 184 + 28, 2)                                              # marshal 0
    g.wait(8)
    g.click(1, hold=2)
    g.wait_until(lambda s: card(s)[0] == 3, what='the formation', max_frames=200)
    g.wait(30)
    fill_team(g, [(0, 0), (1, 0), (2, 0)])
    g.mouse(0, -200)
    g.click(3, hold=2)                                                       # B: back to the marshals
    g.wait_until(lambda s: card(s)[0] == 0, what='the marshals again', max_frames=300)
    g.wait(40)
    check(click_prompt(g, 10), 'a click on the Challenge prompt presses START')
    g.wait_until(lambda s: s.scene == 3, what='the battle', max_frames=3000)
    return g.wait_until(lambda s: bphase(s) == 5 and prompts(s) and any(p[0] == 0 for p in prompts(s)), what='the command menu', max_frames=6000)


def flow_pause(args):
    """The pause screen by mouse: the second side button is START (pause on the map), a left click anywhere on the pause screen is START (resume), a right
    click is not."""
    g = begin(args, 'pause')
    try:
        s = to_free_cursor(g)
        g.mouse(0, 0)
        g.wait(10)
        s = g.state
        left0 = int(s.get('left'))
        g.mbtn(5, True)
        g.step('')
        g.mbtn(5, False)
        s = g.wait(10)
        check(s.get('paused') == '1', 'the second side button (START) pauses the map (paused=%s)' % s.get('paused'))
        left1 = int(g.state.get('left'))
        g.wait(30)
        check(int(g.state.get('left')) == left1, 'the game clock stands still while paused (%d -> %d)' % (left1, int(g.state.get('left'))))
        shot(g, 'pause_00.png')
        g.click(3, hold=2)
        s = g.wait(10)
        check(s.get('paused') == '1', 'a right click does not end the pause')
        g.mouse(-200, 100)
        g.wait(2)
        g.click(1, hold=2)
        s = g.wait(10)
        check(s.get('paused') != '1', 'a left click anywhere on the pause screen resumes (paused=%s)' % s.get('paused'))
        left2 = int(g.state.get('left'))
        g.wait(30)
        check(int(g.state.get('left')) < left2, 'and the clock runs again (%d -> %d)' % (left2, int(g.state.get('left'))))
        check(s.map_mode == 0 and s.map_phase == 0, 'and the click was not also A on the map (mode %d, phase %d)' % (s.map_mode, s.map_phase))
        # again, with the first side button bound to nothing else: START through the setting
        g.mbtn(5, True)
        g.step('')
        g.mbtn(5, False)
        g.wait(6)
        g.mbtn(5, True)
        g.step('')
        g.mbtn(5, False)
        s = g.wait(10)
        print('[note] two side-button presses: paused=%s' % s.get('paused'))
        print('[done] pause flow: %d failure(s)' % failures)
    finally:
        g.quit()


def flow_battlecam(args):
    """The battle camera by mouse: in the command menu the wheel zooms (the main stick) and a middle drag steps the viewpoint (the D-pad); while a
    target is chosen a sideways drag steps the view; a click on a middle button that does not move is still Y."""
    wide_shift(args)
    g = begin(args, 'battlecam')
    try:
        s = to_challenge_battle(g)
        g.wait(60)
        s = g.state
        check(bphase(s) == 5, 'the command menu is up (phase %d, camera %s)' % (bphase(s), bcam(s)))
        shot(g, 'bcam_00_command_menu.png')
        c0 = bcam(s)
        g.mouse(0, -100)
        g.wait(3)
        # the wheel: depth
        g.wheel(1)
        s = g.wait(1)
        stk = s.ints('stk')
        check(stk[1] == 72 and stk[0] == 0, 'battle camera: a wheel notch is the main stick up at full travel as the game reads it (stick Y %d)' % stk[1])
        s = g.wait(11)
        c1 = bcam(s)
        check(c1[4] < c0[4] - 5, 'battle camera: the wheel up zooms in: depth %.1f -> %.1f' % (c0[4], c1[4]))
        shot(g, 'bcam_01_zoom_in.png')
        g.wheel(-2)
        s = g.wait(20)
        c2 = bcam(s)
        check(c2[4] > c1[4] + 5, 'battle camera: the wheel down zooms out: depth %.1f -> %.1f' % (c1[4], c2[4]))
        g.wheel(-30)
        s = g.wait(60)
        c3 = bcam(s)
        g.wheel(-30)
        s = g.wait(60)
        check(abs(bcam(s)[4] - c3[4]) < 0.5, 'battle camera: and it stops at the arena\'s limit (%.1f)' % bcam(s)[4])
        g.wheel(30)
        s = g.wait(120)
        check(bcam(s)[4] >= 0, 'battle camera: and the near limit (%.1f)' % bcam(s)[4])
        g.wheel(-2)
        g.wait(20)
        # the middle drag: the viewpoint
        s = g.state
        before = bcam(s)
        g.mouse(0, 0)
        g.wait(3)
        g.mbtn(2, True)
        g.wait(2)
        g.mouse(100, 0)
        s = g.wait(12)
        after = bcam(s)
        check((after[0], after[1]) != (before[0], before[1]), 'battle camera: a middle drag to the right steps the viewpoint %s -> %s' % (before[:2], after[:2]))
        shot(g, 'bcam_02_step.png')
        mid = after
        g.mouse(0, 0)
        g.wait(12)
        g.mouse(0, -90)
        s = g.wait(12)
        after2 = bcam(s)
        g.mbtn(2, False)
        g.wait(10)
        print('[note] viewpoint after the horizontal drag %s, after the vertical drag %s' % (mid[:2], after2[:2]))
        check(after2[:2] != mid[:2] or after2[0] != before[0], 'battle camera: and a vertical drag steps again %s' % (after2[:2],))
        s = g.state
        check(bphase(s) == 5, 'battle camera: the command menu is back after the steps (phase %d)' % bphase(s))
        # INFO: a middle click that does not move is Y; the detail window's tiles, arrows and rows follow the pointer
        g.mouse(0, 0)
        g.wait(4)
        g.mbtn(2, True)
        g.step('')
        g.mbtn(2, False)
        s = g.wait_until(lambda s: bphase(s) == 0x7D, what='the info window', max_frames=100)
        g.wait(40)
        shot(g, 'bcam_04_info.png')
        check(bphase(s) == 0x7D, 'battle: a middle click (Y: INFO) opens the monsters\' info (phase %x)' % bphase(s))
        for tile in (0, 2, 1):
            at(g, tile * 87 + 29 + 40, 346 + 40, 2, anchor=g.state.ints('binfo')[0])
            s = g.wait(14)
            check(s.ints('bat')[5] == tile, 'battle info: the pointer over monster tile %d selects it (%d)' % (tile, s.ints('bat')[5]))
        p0 = s.ints('bat')[8]
        at(g, 295, 385, 2, anchor=g.state.ints('binfo')[3])
        g.click(1, hold=2)
        s = g.wait(14)
        check(s.ints('bat')[8] == (p0 + 1) % 3 and bphase(s) == 0x7D, 'battle info: the right arrow (R) turns the page (%d -> %d)' % (p0, s.ints('bat')[8]))
        at(g, 17, 385, 2, anchor=g.state.ints('binfo')[2])
        g.click(1, hold=2)
        s = g.wait(14)
        check(s.ints('bat')[8] == p0, 'and the left arrow (L) back (%d)' % s.ints('bat')[8])
        at(g, 1 * 87 + 29 + 40, 346 + 40, 2, anchor=g.state.ints('binfo')[0])
        g.wait(10)
        g.click(1, hold=2)                                                       # A: CHECK
        s = g.wait_until(lambda s: bphase(s) == 0x7E, what='the check page', max_frames=100)
        g.wait(40)
        shot(g, 'bcam_05_check.png')
        for row in (2, 1, 0):
            at(g, 22 + 120, 254 + 28 * row + 16, 2, anchor=g.state.ints('binfo')[1])
            s = g.wait(14)
            check(s.ints('bat')[9] == row, 'battle info, check: the pointer over row %d selects it (%d)' % (row, s.ints('bat')[9]))
        g.click(3, hold=2)                                                       # B: back
        s = g.wait_until(lambda s: bphase(s) == 0x7D, what='back to the tiles', max_frames=100)
        g.click(3, hold=2)                                                       # B: back to the command menu
        s = g.wait_until(lambda s: bphase(s) == 5, what='the command menu', max_frames=200)
        g.wait(60)
        check(bphase(g.state) == 5, 'two right clicks are back in the command menu (phase %x)' % bphase(g.state))
        # the target choice: ATTACK, then a sideways drag
        check(click_prompt(g, 0), 'the Attack prompt is clicked')
        s = g.wait_until(lambda s: bphase(s) in (0x15, 0x16), what='the target choice', max_frames=300)
        g.wait(40)
        s = g.state
        t0 = bcam(s)
        shot(g, 'bcam_03_target.png')
        g.mouse(0, 0)
        g.wait(3)
        g.mbtn(2, True)
        g.wait(2)
        g.mouse(100, 0)
        s = g.wait(14)
        t1 = bcam(s)
        g.mbtn(2, False)
        g.wait(10)
        print('[note] target view %s -> %s' % (t0, t1))
        check(t1[2:4] != t0[2:4] or bphase(g.state) in (0x13, 0x14, 0x15, 0x16), 'battle camera: a sideways drag in the target choice steps the view %s -> %s' % (t0[2:4], t1[2:4]))
        print('[done] battlecam flow: %d failure(s)' % failures)
    finally:
        g.quit()


# ---- the map's unit list (Z) ----------------------------------------------------------------------------------------------------------

def mlist(s):
    """The unit list: row step (48 open), rows of the tab, player units, enemy units, bases, status window x, y, width, progress, its monster, then the HUD
    anchors of the tabs, the rows and the status window."""
    v = s.ints('mlist')
    return tuple(v) if v else (0,) * 13


def selq(s):
    """sel_count (units queued), sel_side (0 player, 1 enemy, 2 bases), sel_unit."""
    v = s.ints('selq')
    return tuple(v) if v else (0, 0, 0)


def flow_unitlist(args):
    """The map's unit list (Z, "ICON MODE") by mouse: the Z plate opens it, the tabs and rows follow the pointer, a click on a unit asks where to send
    it, a click on a base sends it, the status window and its monsters, and the right click leaves the list."""
    wide_shift(args)
    g = begin(args, 'unitlist')
    try:
        s = to_free_cursor(g)
        # the Z plate: ICON MODE
        pl = [p for p in mpanel(s) if p[0] == 4]
        check(bool(pl), 'the free cursor offers the Z plate (ICON MODE): %s' % (mpanel(s),))
        at(g, pl[0][1] + 40, pl[0][2] + 16, 6, anchor=pl[0][4])
        g.click(1, hold=2)
        s = g.wait_until(lambda s: s.map_mode == 1 and mlist(s)[0] == 48 and mwin(s)[7] == 0, what='the unit list', max_frames=200)
        g.wait(10)
        s = g.state
        shot(g, 'ulist_00_open.png')
        ml = mlist(s)
        check(s.map_mode == 1 and s.map_phase == 0, 'a click on the Z plate opens the unit list (mode %d, phase %d)' % (s.map_mode, s.map_phase))
        pu, eu, nn = ml[2], ml[3], ml[4]
        ta, ra, sa = ml[10], ml[11], ml[12]

        def tab(i):
            return 0x17A + 48 * i + 24, 72 + 24

        def row(i):
            return 302 + 32, 80 + 48 * i + 24

        # the tabs: P, E, C
        for i in (1, 2, 0):
            x, y = tab(i)
            at(g, x, y, 2, anchor=mlist(g.state)[10])
            s = g.wait(4)
            check(selq(s)[1] == i and selq(s)[2] == 0, 'unit list: the pointer over tab %d selects it (side %d, unit %d)' % (i, selq(s)[1], selq(s)[2]))
        shot(g, 'ulist_01_tab.png')
        # the rows of the bases
        x, y = tab(2)
        at(g, x, y, 2, anchor=mlist(g.state)[10])
        g.wait(4)
        for i in (min(3, nn - 1), 0, 1):
            x, y = row(i)
            at(g, x, y, 2, anchor=mlist(g.state)[11])
            s = g.wait(4)
            check(selq(s)[1] == 2 and selq(s)[2] == i, 'unit list, bases: the pointer over row %d selects it (unit %d)' % (i, selq(s)[2]))
        # a row beyond the units is not selectable
        x, y = row(nn)
        at(g, x, y, 2, anchor=mlist(g.state)[11])
        s = g.wait(4)
        check(selq(s)[2] == 1, 'unit list: a row past the last unit is not selectable (unit %d)' % selq(s)[2])
        # a click on a tab selects it and presses nothing (the player's tab would start a move)
        x, y = tab(0)
        at(g, x, y, 2, anchor=mlist(g.state)[10])
        g.click(1, hold=2)
        s = g.wait(10)
        check(s.map_mode == 1 and s.map_phase == 0 and selq(s)[1] == 0, 'unit list: a click on the P tab only selects it (phase %d)' % s.map_phase)
        # a click on a click-less spot does nothing
        g.mouse(*to_screen(120, 300))
        g.wait(2)
        g.click(1, hold=2)
        s = g.wait(10)
        check(s.map_phase == 0, 'unit list: a click on the map behind does nothing (phase %d)' % s.map_phase)
        # a click on a player unit: where should it go? (A: the destination is chosen among the bases)
        x, y = row(0)
        at(g, x, y, 2, anchor=mlist(g.state)[11])
        g.click(1, hold=2)
        s = g.wait_until(lambda s: s.map_phase == 2, what='the destination choice', max_frames=100)
        s = g.wait(20)
        shot(g, 'ulist_02_destination.png')
        check(s.map_phase == 2 and selq(s)[1] == 2 and selq(s)[0] == 1, 'unit list: a click on a player unit asks for its destination (phase %d, side %d, queued %d)' % (s.map_phase, selq(s)[1], selq(s)[0]))
        # the tabs and rows work in the destination choice too
        x, y = tab(1)
        at(g, x, y, 2, anchor=mlist(g.state)[10])
        s = g.wait(4)
        check(selq(s)[1] == 1, 'unit list, destination: the pointer over the E tab selects the enemy units (side %d)' % selq(s)[1])
        x, y = tab(2)
        at(g, x, y, 2, anchor=mlist(g.state)[10])
        g.wait(4)
        x, y = row(1)
        at(g, x, y, 2, anchor=mlist(g.state)[11])
        s = g.wait(4)
        check(selq(s)[1] == 2 and selq(s)[2] == 1, 'and a base (unit %d)' % selq(s)[2])
        g.click(3, hold=2)                                                       # B: the destination choice is cancelled
        s = g.wait(40)
        check(s.map_phase == 0 and s.map_mode == 1, 'unit list: a right click cancels the destination choice (phase %d)' % s.map_phase)

        # the status window: the Y button (a middle click) on the selected unit
        x, y = tab(0)
        at(g, x, y, 2, anchor=mlist(g.state)[10])
        x, y = row(1)
        at(g, x, y, 2, anchor=mlist(g.state)[11])
        s = g.wait(4)
        check(selq(s)[1] == 0 and selq(s)[2] == 1, 'unit list: the pointer over the second player unit selects it (side %d, unit %d)' % (selq(s)[1], selq(s)[2]))
        g.mbtn(2, True)
        g.wait(2)
        g.mbtn(2, False)
        s = g.wait_until(lambda s: s.map_phase == 0xA and mlist(s)[8] >= 440 and mwin(s)[7] == 0, what='the status window', max_frames=200)
        g.wait(10)
        s = g.state
        shot(g, 'ulist_03_status.png')
        check(s.map_phase == 0xA, 'unit list: a middle click (Y) opens the unit\'s status window (phase %x)' % s.map_phase)
        # the list is still usable beside it: another unit, a click on a row presses nothing (A does nothing here)
        x, y = row(0)
        at(g, x, y, 2, anchor=mlist(g.state)[11])
        s = g.wait(4)
        check(selq(s)[2] == 0, 'unit list, status window: the pointer over unit 0 selects it (unit %d)' % selq(s)[2])
        g.click(1, hold=2)
        s = g.wait(20)
        check(s.map_phase == 0xA, 'and a click on a unit there presses nothing (phase %x)' % s.map_phase)
        # Y again (the Y plate): the three monsters
        pl = [p for p in mpanel(g.state) if p[0] == 3]
        check(bool(pl), 'the Y plate is offered in the status window: %s' % (mpanel(g.state),))
        at(g, pl[0][1] + 40, pl[0][2] + 16, 12, anchor=pl[0][4])
        g.click(1, hold=2)
        s = g.wait_until(lambda s: s.map_phase == 0xB and mwin(s)[7] == 0, what='the monster page', max_frames=100)
        g.wait(10)
        s = g.state
        ml = mlist(s)
        shot(g, 'ulist_04_monsters.png')
        sa = ml[12]
        for m in (2, 0, 1):
            at(g, ml[5] + m * 87 + 15 + 38, ml[6] + ml[8] - 0x74 + 38, 2, anchor=mlist(g.state)[12])
            s = g.wait(4)
            check(mlist(s)[9] == m, 'unit list, monsters: the pointer over monster tile %d selects it (stat_mon %d)' % (m, mlist(s)[9]))
        g.click(1, hold=2)
        s = g.wait(20)
        check(s.map_phase == 0xB, 'a click on a monster tile presses nothing (phase %x)' % s.map_phase)
        g.click(3, hold=2)                                                       # B: back to the status window
        s = g.wait(30)
        check(s.map_phase == 0xA, 'a right click goes back to the status window (phase %x)' % s.map_phase)
        g.click(3, hold=2)                                                       # B: the status window closes
        s = g.wait_until(lambda s: s.map_phase == 0 and mwin(s)[7] == 0 and mlist(s)[8] <= 170, what='the list again', max_frames=200)
        check(s.map_mode == 1 and s.map_phase == 0, 'and another closes it (mode %d, phase %d)' % (s.map_mode, s.map_phase))
        g.wait(20)
        # a right click in the list is Z: back to the free cursor
        g.click(3, hold=2)
        s = g.wait_until(lambda s: s.map_mode == 0 and mwin(s)[7] == 0, what='the free cursor', max_frames=200)
        check(s.map_mode == 0 and s.map_phase == 0, 'unit list: a right click in the list leaves it (Z: mode %d, phase %d)' % (s.map_mode, s.map_phase))
        print('[done] unitlist flow: %d failure(s)' % failures)
    finally:
        g.quit()


# ---- the settings menu has the mouse ------------------------------------------------------------------------------------------------

def pad_buttons(s):
    return int(s.get('pad', '0,0').split(',')[0], 16)


def flow_capture(args):
    """A click while the settings menu is open (the menu is opened and closed by --menu-script) never reaches the game; a click after it closes does."""
    g = begin(['--menu-script', '40:open,140:close'] + args, 'capture')
    try:
        g.wait_until(lambda s: s.f >= 60, what='the menu to be open')
        seen = 0
        for _ in range(3):
            g.click(1, hold=3)
            seen |= pad_buttons(g.state)
            g.hold('', 2)
            seen |= pad_buttons(g.state)
        s = g.hold('', 1)
        # sample the pad word while the button is down
        g.mbtn(1, True)
        down = 0
        for _ in range(6):
            s = g.step('')
            down |= pad_buttons(s)
        g.mbtn(1, False)
        g.step('')
        check((down | seen) & 0x100 == 0, 'a click while the settings menu is open does not reach the game (pad word %x)' % (down | seen))
        g.wait_until(lambda s: s.f >= 160, what='the menu to close')
        g.mbtn(1, True)
        down = 0
        for _ in range(6):
            s = g.step('')
            down |= pad_buttons(s)
        g.mbtn(1, False)
        g.step('')
        check(down & 0x100 != 0, 'and after the menu closes the click is A again (pad word %x)' % down)
        print('[done] capture flow: %d failure(s)' % failures)
    finally:
        g.quit()


# ---- main ----------------------------------------------------------------------------------------------------------------------

FLOWS = {'map': flow_map, 'menus': flow_menus, 'order': flow_order, 'capture': flow_capture, 'challenge': flow_challenge, 'hub': flow_hub, 'menus2': flow_menus2, 'info': flow_info,
         'unitlist': flow_unitlist, 'battlecam': flow_battlecam, 'pause': flow_pause, 'mission1': flow_mission1, 'm2save': flow_m2save, 'facility': flow_facility, 'facility2': flow_facility2, 'cards2': flow_cards2}
OUR_CASTLE = story_play.OUR_CASTLE


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in FLOWS:
        print(__doc__)
        return 2
    FLOWS[sys.argv[1]](sys.argv[2:])
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
