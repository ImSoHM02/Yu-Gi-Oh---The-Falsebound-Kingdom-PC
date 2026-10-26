#!/usr/bin/env python3
"""Prints a scripted input (--input-script) that plays story mode from the title screen into the first mission's map scene.

The game takes its pad input at fixed frames, so the script is a timetable of the first story (Yugi's war campaign,
mission 1, y01.lsc), measured in game frames of an unpaced run (PORT_TURBO=1; a paced run reaches the same frames).

Run it with `--movie-file none` (2026-10-09): the title's opening movie plays now, and the timetable below is the one of the runs
without it. With the movie the first START ends the movie (from movie frame 240, game frame 365) and a second one is PUSH START, and every
later frame moves. For anything longer than the first minutes use `port/tools/autoplay.py` and `story_play.py`
(a controller that plays from the game's state, port/docs/playability.md), which is not timed.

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
after that point. `--battle FRAMES` plays on instead: it stops the A presses at 8140 (a further A in the base menu's team list
takes the order back) and sends the first team to the enemy castle and into the first battle:

    8020  A (in the story timetable)   the base menu on the castle ("Choose a team.", 8060 A, then "Where should the team go?")
    8160  LX=100 for 105 frames        the cursor moves right to the enemy castle (about 13 map units per frame at full stick)
    8300  A                            the order (a team that is ordered out stays in its base while the base menu is open:
                                       map_unit_leave_base returns 0 for mode 2, phases 0xA and 0xB, so the order is not enough)
    8340  B, 8380 B                    close the base menu: the team marches (0.5 map units per frame, about 1,100 frames)
    9020 on, every 40  A               the wolf's event window (map mode 3, about frame 9009), the engagement (mode 9, 9157),
                                       then the battle: A is the first command (attack) of each monster's turn; the battle
                                       ends when the monsters are out of energy and the results come at about frame 11900;
                                       the map scene is back at about 12500

The frames are those of an unpaced run of the current build; a change in what the game does moves them. A change in what the game does at a frame (a decomp fix, a different timing) moves these numbers: the
status line of a run says `scene 1` when the Team Make Up menu is open and `scene 6` in the map scene; adjust the
B and START frames if they no longer match.

    python port/tools/story_input.py [--random-soak FRAMES] [--battle FRAMES] [--seed N] [--shots FIRST,LAST,STEP]
"""
import argparse
import random


def timetable():
    ev = ['400:START', '480:A', '560:A', '700:A']
    ev += ['%d:A' % f for f in range(1100, 6690, 30)]
    ev += ['6780:B', '7000:START']
    ev += ['%d:A' % f for f in range(7300, 8200, 40)]
    return ev


def battle(last):
    """The story timetable up to the order, the order, closing the base menu, and A every 40 frames until `last`."""
    ev = [e for e in timetable() if int(e.split(':')[0]) < 8140]
    ev += ['8160:LX=100/105', '8300:A', '8340:B', '8380:B']
    ev += ['%d:A' % f for f in range(9020, last, 40)]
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
    ap.add_argument('--battle', type=int, default=0, metavar='FRAMES', help='send the first team to the enemy castle and through the first battle, pressing A until this frame')
    ap.add_argument('--seed', type=int, default=20261008)
    ap.add_argument('--shots', metavar='FIRST,LAST,STEP', help='print a --shot list instead of the script')
    args = ap.parse_args()
    if args.shots:
        first, last, step = (int(x) for x in args.shots.split(','))
        print(','.join(str(f) for f in range(first, last, step)))
        return
    ev = battle(args.battle) if args.battle else timetable()
    if args.random_soak:
        ev += random_soak(8300, 8300 + args.random_soak, args.seed)
    if len(ev) > 1024:
        raise SystemExit('too many events for --input-script (limit 1024)')
    print(','.join(ev))


if __name__ == '__main__':
    main()
