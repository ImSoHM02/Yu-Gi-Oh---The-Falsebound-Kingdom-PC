#!/usr/bin/env python3
"""Mouse flows for the PC port (port/docs/mouse.md): plays the game with injected mouse events, through --autoplay.

Every mouse event is injected inside the game process (Aurora's input router, a synthetic mouse source): nothing here touches the real
mouse or keyboard. Run it on the second monitor (PORT_WINDOW_POS=2080,100 is the default below) with the scratch memory card.

    python port/tools/mouse_flows.py map     [--aspect wide --window 1600x900]    the map scene: pointer, hover, click, wheel, drag, edge scroll
    python port/tools/mouse_flows.py menus   [...]                                title and map menus: hover and click
    python port/tools/mouse_flows.py order   [...]                                a team ordered out of the castle with the mouse

Prints `[check] PASS/FAIL` lines (exit status 1 on a failure) and writes screenshots to --shots (default
%LOCALAPPDATA%/Temp/ps/reference/mouse_review).
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

os.environ.setdefault('YUGIOH_EXE', '<home>/AppData/Local/Temp/ps/fbku/yugioh_fk.exe')
os.environ.setdefault('YUGIOH_CARD_DIR', '<home>/AppData/Local/Temp/ps/fbku_card')

import story_play  # noqa: E402
from autoplay import start  # noqa: E402

SHOTS = os.path.join(os.environ.get('LOCALAPPDATA', '.'), 'Temp', 'ps', 'reference', 'mouse_review')
LOGS = os.path.join(os.environ.get('LOCALAPPDATA', '.'), 'Temp', 'ps', 'fbku_logs')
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


def begin(args, name):
    os.makedirs(LOGS, exist_ok=True)
    g = start(args, log_path=os.path.join(LOGS, name + '.log'))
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
        g.wait(10)
        s = g.wait(30)
        a = s.ptr
        s = g.wait(30)
        b = s.ptr
        check(math.hypot(a[0] - b[0], a[1] - b[1]) < 3.0, 'back in the middle the map stays put')

        print('[done] map flow: %d failure(s)' % failures)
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
        g.press('START', after=40)
        g.wait_until(lambda s: title_state(s)[0] == 4, what='the NEW GAME / LOAD GAME menu')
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


# ---- main ----------------------------------------------------------------------------------------------------------------------

FLOWS = {'map': flow_map, 'menus': flow_menus}


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in FLOWS:
        print(__doc__)
        return 2
    FLOWS[sys.argv[1]](sys.argv[2:])
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
