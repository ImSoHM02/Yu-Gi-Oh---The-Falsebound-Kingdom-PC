#!/usr/bin/env python3
"""Prints a scripted input (--input-script) that plays story mode from the title screen into the first mission's map scene.

The game takes its pad input at fixed frames, so the script is a timetable of the first story (Yugi's war campaign,
mission 1, y01.lsc), measured in game frames of an unpaced run (PORT_TURBO=1; a paced run reaches the same frames):

    400   START               title: PUSH START
    480   A                   NEW GAME
    560   A                   STORY
    700   A                   hero select (Yugi); the "WAR CAMPAIGN" card and a quotation follow
    1100 to 6660, every 30    A (closes every dialogue window of the story scene; the first dialogue segment is 27 messages
                              with fades and waits in between)
    6780  B                   the Team Make Up menu (card menu, scene 1) opens at about frame 6690; B leaves it
    7000  START               the world map's menu (ASSEMBLE TEAM, CONFIG, SAVE, START BATTLE): START BATTLE
    7300 to 8200, every 40    A (the second dialogue segment, then the map scene's own first window)

After frame 8300 the map scene (scene 6) shows "Where should the team go?". `--random-soak` appends random pad actions
after that point. A change in what the game does at a frame (a decomp fix, a different timing) moves these numbers: the
status line of a run says `scene 1` when the Team Make Up menu is open and `scene 6` in the map scene; adjust the
B and START frames if they no longer match.

    python port/tools/story_input.py [--random-soak FRAMES] [--seed N] [--shots FIRST,LAST,STEP]
"""
import argparse
import random


def timetable():
    ev = ['400:START', '480:A', '560:A', '700:A']
    ev += ['%d:A' % f for f in range(1100, 6690, 30)]
    ev += ['6780:B', '7000:START']
    ev += ['%d:A' % f for f in range(7300, 8200, 40)]
    return ev


def random_soak(first, last, seed):
    rng = random.Random(seed)
    choices = ['A', 'A', 'A', 'B', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'LX=100', 'LX=-100', 'LY=100', 'LY=-100', 'CX=100', 'CX=-100',
               'CY=100', 'CY=-100', 'L', 'R', 'X', 'Y']
    ev = []
    f = first
    while f < last:
        c = rng.choice(choices)
        hold = rng.choice([4, 4, 4, 10, 30]) if '=' in c else 4
        ev.append('%d:%s/%d' % (f, c, hold))
        f += rng.choice([20, 30, 45, 60])
    return ev


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--random-soak', type=int, default=0, metavar='FRAMES', help='append random pad actions for this many frames after frame 8300')
    ap.add_argument('--seed', type=int, default=20261008)
    ap.add_argument('--shots', metavar='FIRST,LAST,STEP', help='print a --shot list instead of the script')
    args = ap.parse_args()
    if args.shots:
        first, last, step = (int(x) for x in args.shots.split(','))
        print(','.join(str(f) for f in range(first, last, step)))
        return
    ev = timetable()
    if args.random_soak:
        ev += random_soak(8300, 8300 + args.random_soak, args.seed)
    if len(ev) > 1024:
        raise SystemExit('too many events for --input-script (limit 1024)')
    print(','.join(ev))


if __name__ == '__main__':
    main()
