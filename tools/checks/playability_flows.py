#!/usr/bin/env python3
"""The playability flows of docs/playability.md, as one tool: `win`, `lose`, `saveload`, `emptycard`, `soak`.

    python tools/checks/playability_flows.py win                 # boot, mission 1 won (both teams to Makhad), mission 2's map
    python tools/checks/playability_flows.py lose                # mission 1 lost, retried
    python tools/checks/playability_flows.py saveload            # win, save, quit, restart, LOAD GAME, compare
    python tools/checks/playability_flows.py emptycard           # LOAD GAME on an empty card, a corrupt, a truncated and a wrong-version file
    python tools/checks/playability_flows.py soak --frames 54000 --chaos 0.3 [--paced]

Each flow starts `yugioh_fk.exe --autoplay` (YUGIOH_EXE, YUGIOH_DISC, `--card-dir`; unpaced and muted unless --paced) and drives it with
story_play.py. They print what happened and exit non-zero when a check fails. Screenshots go to --shots (outside the repository).
The opening movie is off (--movie-file none) because the flows are timed from the title screen without it; `--movie` plays it and
presses START at the movie's frame 240 to skip it.
"""
import argparse
import os
import random
import shutil
import sys

_here = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [_here, os.path.dirname(_here)]  # tools/checks and tools/ (autoplay, story_*)
from story_play import *  # noqa: E402,F401,F403
import story_play  # noqa: E402
import autoplay  # noqa: E402

BUTTONS = ['A', 'B', 'X', 'Y', 'Z', 'L', 'R', 'START', 'UP', 'DOWN', 'LEFT', 'RIGHT']


class Checks:
    def __init__(self):
        self.failed = 0

    def check(self, ok, what):
        print('[check] %s: %s' % ('PASS' if ok else 'FAIL', what))
        if not ok:
            self.failed += 1


def verbose_log(s, what):
    if what == 'battle':
        print('  %d battle: hp %s' % (s.f, s.get('bhp')))
    else:
        print('  %d scene %d map %s nodeown %s mission %s' % (s.f, s.scene, s.get('map'), s.get('nodeown'), s.get('mission')))


def fresh_card(path):
    shutil.rmtree(path, ignore_errors=True)
    return path


def flow_win(args, chk):
    def script(g):
        boot_to_map(g)
        s = win_mission1(g, log=verbose_log if args.verbose else None)
        chk.check(s.scene == 1 and int(s.get('mission')) == 1, 'mission 1 won: the Team Make Up menu of mission 2 (mission = %s, gold %s)' % (s.get('mission'), s.get('gold')))
        hub_menu_ready(g)
        s = g.press_until(lambda s: s.scene == 6, 'START', every=60, what='the map scene of mission 2')
        s = g.press_until(lambda s: s.scene == 6 and s.map_mode == 0 and s.map_phase == 0, 'A', every=40, max_frames=6000, what='the free cursor')
        chk.check(int(s.get('mission')) == 1 and s.get('nodes') == '6', 'mission 2 map: 6 bases, %s' % s.get('nodeown'))
        if args.shots:
            g.shot(args.shots + '/win_m2_map.png')
        g.wait(5)
    run(script, args=['--frames', str(args.max_frames)], log_path=args.log or None, card=fresh_card(args.card), movie=args.movie_arg)


def flow_lose(args, chk):
    def script(g):
        boot_to_map(g)
        s = lose_mission1(g, log=verbose_log if args.verbose else None)
        chk.check(s.scene == 1 and int(s.get('mission')) == 0, 'mission 1 lost: back in the Team Make Up menu with mission = 0')
        hub_menu_ready(g)
        s = g.press_until(lambda s: s.scene == 6, 'START', every=60, what='the map scene again')
        s = map_intro(g)
        chk.check(s.get('nodeown') == '1,0,2,2' and int(s.get('mission')) == 0, 'the mission starts again: nodes %s' % s.get('nodeown'))
        g.wait(5)
    run(script, args=['--frames', str(args.max_frames)], log_path=args.log or None, card=fresh_card(args.card), movie=args.movie_arg)


def flow_saveload(args, chk):
    card = fresh_card(args.card)
    saved = {}

    def first(g):
        boot_to_map(g)
        win_mission1(g)
        hub_menu_ready(g)
        save_game(g, (args.shots + '/') if args.shots else None)
        s = g.state
        saved.update(mission=s.get('mission'), gold=s.get('gold'), gd=s.get('gd'))
        g.wait(5)
    run(first, args=['--frames', str(args.max_frames)], log_path=args.log or None, card=card, movie=args.movie_arg)
    path = card + '/USA/Card A/A4-GYFE-Yu_Gi_Oh_FK.gci'
    # save version 3 (16-bit monster ids, docs/monster-limit.md 6.2): 0x40 + 37 blocks; builds before it wrote 3 blocks (24,640 bytes)
    size = os.path.getsize(path) if os.path.exists(path) else -1
    chk.check(size in (0x40 + 37 * 0x2000, 24640), 'the card holds A4-GYFE-Yu_Gi_Oh_FK.gci of %d bytes (0x40 + 37 blocks; 24,640 = 3 blocks before save version 3)' % size)

    def second(g):
        g.wait_until(lambda s: s.f >= 400, what='the title')
        s = load_game_from_title(g, (args.shots + '/') if args.shots else None)
        chk.check(s.get('gd') == saved['gd'] and s.get('mission') == saved['mission'] and s.get('gold') == saved['gold'],
                  'LOAD GAME restores the data: mission %s gold %s, GameData CRC %s (saved %s)' % (s.get('mission'), s.get('gold'), s.get('gd'), saved['gd']))
        g.press('A', after=200)
        s = g.press_until(lambda s: s.scene == 5 and s.get('hub', '').startswith('0,'), 'A', every=60, max_frames=3000, what='the world map menu')
        # ASSEMBLE TEAM before anything has rebuilt the army slots: the first 0x14 bytes of slot 0 come from the file, host pointers of
        # the process that saved (the save writes GAMEDATA_SAVE_FILE_SIZE = 0x1160 bytes, 0x14 of them past the pointer-free part)
        g.wait(60)
        g.press('A')
        s = g.wait_until(lambda s: s.scene == 1, max_frames=3000, what='the Team Make Up menu after the load')
        g.wait(120)
        chk.check(g.state is not None and g.state.scene == 1, 'ASSEMBLE TEAM works right after the load (stale pointers in slot 0 are never followed)')
        g.press('B', after=240)
        s = g.press_until(lambda s: s.scene == 6, 'START', every=60, what='the map scene of mission 2 after the load')
        s = g.press_until(lambda s: s.scene == 6 and s.map_mode == 0 and s.map_phase == 0, 'A', every=40, max_frames=6000, what='the free cursor')
        chk.check(int(s.get('mission')) == 1 and s.get('nodes') == '6', 'the loaded game plays mission 2: %s' % s.get('nodeown'))
        g.wait(5)
    run(second, args=['--frames', str(args.max_frames)], log_path=(args.log + '.load') if args.log else None, card=card, movie=args.movie_arg)


def flow_emptycard(args, chk):
    src = args.src_card + '/USA/Card A/A4-GYFE-Yu_Gi_Oh_FK.gci'
    if not os.path.exists(src):
        print('emptycard needs a saved game: run `saveload` first (it leaves %s)' % src)
        chk.failed += 1
        return
    good = open(src, 'rb').read()
    cases = {
        'no card folder': None,
        'empty card': b'',
        'corrupt payload': (lambda d: bytes(d[:0x40 + 0x4400 + 0x300]) + bytes([d[0x40 + 0x4400 + 0x300] ^ 0xFF]) + bytes(d[0x40 + 0x4400 + 0x301:]))(good),
        'truncated file': good[:0x2040],
        'wrong version': (lambda d: bytes(d[:0x40 + 0x4202]) + bytes([d[0x40 + 0x4202] ^ 1]) + bytes(d[0x40 + 0x4203:]))(good),
    }
    for name, data in cases.items():
        card = fresh_card(args.card)
        if data is not None:
            os.makedirs(card + '/USA/Card A')
            if data:
                open(card + '/USA/Card A/A4-GYFE-Yu_Gi_Oh_FK.gci', 'wb').write(data)

        def script(g, name=name):
            g.wait_until(lambda s: s.f >= 400, what='the title')
            s = load_game_from_title(g)
            save = [x for x in s.raw.split() if x.startswith('save=')]
            chk.check(s.scene == 8 and save and not save[0].startswith('save=0,0'), '%s: the game shows its own message (%s) and stays on the title' % (name, save[0] if save else '?'))
            g.press('A', after=120)
            chk.check(g.state.scene == 8, '%s: A closes the message, the title menu is back' % name)
            g.wait(5)
        run(script, args=['--frames', '20000'], log_path=None, card=card, movie=args.movie_arg)


def flow_soak(args, chk):
    rng = random.Random(args.seed)
    stats = {'scenes': {}, 'battles': 0, 'stalls': 0}

    def script(g):
        if args.menus:
            g.wait_until(lambda s: s.f >= 400, what='the title screen')   # chaos from the title on: menus, saves, the team editor, dialogues
        else:
            boot_to_map(g)
            map_intro(g)
            order_from_base(g, OUR_CASTLE, MAKHAD, teams=(0, 1))
        n = 0
        last_key = None
        last_change = g.state.f
        start = g.state.f
        pad_until = 0
        pad = ''
        while g.state is not None and g.state.f - start < args.frames:
            s = g.state
            stats['scenes'][s.scene] = stats['scenes'].get(s.scene, 0) + 1
            key = (s.scene, s.get('map'), s.get('bat'), s.get('hub'), s.get('evt'), s.get('cardmenu'), s.get('mission'))
            if key != last_key:
                last_key = key
                last_change = s.f
            if args.shots and s.f - last_change == 2000 and not stats.get('stall_shot'):
                stats['stall_shot'] = True
                g.shot('%sstall_f%d_scene%d.png' % (args.shots.rstrip('/') + '/', s.f, s.scene))
                print('[soak] no change of state for 2,000 frames at frame %d: scene %d %s' % (s.f, s.scene, s.raw[:200]))
            if s.f - last_change > 30000:
                stats['stalls'] += 1
                print('[soak] no change of state for 30,000 frames at frame %d: scene %d %s' % (s.f, s.scene, s.raw[:160]))
                last_change = s.f
            if n >= pad_until:
                if rng.random() < args.chaos:
                    # random noise: a button, or a stick push, for a few frames
                    if rng.random() < 0.5:
                        pad = rng.choice(BUTTONS)
                    else:
                        pad = 'LX=%d LY=%d' % (rng.choice([-100, -50, 0, 50, 100]), rng.choice([-100, -50, 0, 50, 100]))
                    pad_until = n + rng.choice([4, 4, 8, 20])
                else:
                    pad = ''
                    # the sane policy (A on windows, battles, popups) when the noise is not running
                    if (n % 40) < 4 and (s.scene in (5, -2, 1, 3) or (s.scene == 6 and (s.map_mode in (3, 9, 4) or popup_active(s)))
                                         or (args.menus and s.scene == 8)):
                        pad = 'A'
                    pad_until = n + 1
            g.step(pad)
            n += 1
        s = g.state
        print('[soak] %d frames, scenes %s, last state: %s' % (g.frames, stats['scenes'], s.raw[:200] if s else 'the game ended'))
        chk.check(s is not None, 'the game is still running after %d frames of chaos %.2f' % (args.frames, args.chaos))
        g.wait(5)
    env = {'PORT_TURBO': '0'} if args.paced else None
    run(script, args=['--frames', str(args.frames + 60000)], log_path=args.log or None, card=fresh_card(args.card), movie=args.movie_arg, env_extra=env)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('flow', choices=['win', 'lose', 'saveload', 'emptycard', 'soak'])
    ap.add_argument('--card', default=os.environ.get('YUGIOH_CARD_DIR_FLOWS') or autoplay.scratch_dir('flows', 'card'),
                    help='the memory card folder of the run; it is deleted first (never your own card)')
    ap.add_argument('--src-card', default=autoplay.scratch_dir('flows', 'card'), help='emptycard: where a saved game is taken from')
    ap.add_argument('--shots', default='', help='folder for screenshots (outside the repository)')
    ap.add_argument('--log', default='', help='game log file')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--movie', action='store_true', help='play the opening movie (flows then skip it with START)')
    ap.add_argument('--frames', type=int, default=54000, help='soak: game frames')
    ap.add_argument('--chaos', type=float, default=0.3, help='soak: chance per input slot of a random button or stick')
    ap.add_argument('--seed', type=int, default=20261009)
    ap.add_argument('--paced', action='store_true', help='soak: real time at 30 Hz instead of unpaced')
    ap.add_argument('--menus', action='store_true', help='soak: chaos from the title screen on (menus, saves, the team editor), no mission orders')
    ap.add_argument('--max-frames', type=int, default=200000)
    args = ap.parse_args()
    args.movie_arg = None if args.movie else 'none'
    story_play.SKIP_MOVIE = bool(args.movie)
    if args.shots:
        os.makedirs(args.shots, exist_ok=True)
    chk = Checks()
    {'win': flow_win, 'lose': flow_lose, 'saveload': flow_saveload, 'emptycard': flow_emptycard, 'soak': flow_soak}[args.flow](args, chk)
    print('%d check(s) failed' % chk.failed)
    sys.exit(1 if chk.failed else 0)


if __name__ == '__main__':
    main()
