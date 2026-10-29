#!/usr/bin/env python3
"""Memory card edge cases (release-checklist.md P6, R10; playability.md "Memory card edge cases"), as scripted runs.

    python port/tools/card_flows.py [case ...] [--card DIR] [--shots DIR]
    python port/tools/card_flows.py --list

Each case builds a scratch memory card folder (`--card`, deleted first: never your own card) with dummy files of another game, a save or a
damaged save, starts `yugioh_fk.exe --autoplay --start-mission y02` (or the title for the load cases), saves at the world map menu (Z) or
loads from the title, and checks what the game showed (its SaveCtx message id on the state line), what is on the card afterwards and that
the game is still running. Screenshots (in-app, `SHOT`) go to --shots. Uses autoplay.py's YUGIOH_EXE, YUGIOH_DISC, PORT_WINDOW_POS.

Dummy files are GCI files of a made-up game (`01-GZZE-dummyNNN.gci`, zero bodies) whose block counts fill the 2043-block card of Aurora's
GCI folder (CardGciFolder: 2048 blocks of 8 KiB less the 5 system blocks, 127 directory entries).
"""
import argparse
import os
import shutil
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from story_play import *  # noqa: E402,F401,F403

SAVE_NAME = 'A4-GYFE-Yu_Gi_Oh_FK.gci'
SAVE_SIZE = 0x40 + 0x6000
BLOCK = 0x2000
CARD_BLOCKS = 2043
MAX_FILES = 127
# PC payload (include/game/save.h under TARGET_PC): body offset 0x4400, GAMEDATA_SAVE_SIZE bytes, rounded up to 32 in the file
PAYLOAD = 0x40 + 0x4400


def dummy_gci(i, blocks):
    name = b'dummy%03d' % i
    h = bytearray(0x40)
    h[0:4] = b'GZZE'
    h[4:6] = b'01'
    h[6] = 0xFF
    h[8:8 + len(name)] = name
    struct.pack_into('>I', h, 0x28, 0)
    struct.pack_into('>I', h, 0x2C, 0xFFFFFFFF)  # no icon
    struct.pack_into('>H', h, 0x36, 5)
    struct.pack_into('>H', h, 0x38, blocks)
    h[0x3A:0x3C] = b'\xff\xff'
    struct.pack_into('>I', h, 0x3C, 0xFFFFFFFF)  # no comment
    return '01-GZZE-%s.gci' % name.decode(), bytes(h) + bytes(blocks * BLOCK)


def card_a(card):
    return os.path.join(card, 'USA', 'Card A')


def card_b(card):
    return os.path.join(card, 'USA', 'Card B')


def fill(folder, blocks_list):
    os.makedirs(folder, exist_ok=True)
    for i, b in enumerate(blocks_list):
        name, data = dummy_gci(i, b)
        with open(os.path.join(folder, name), 'wb') as f:
            f.write(data)


def save_of(card, slot='A'):
    p = os.path.join(card_a(card) if slot == 'A' else card_b(card), SAVE_NAME)
    return open(p, 'rb').read() if os.path.exists(p) else None


def save_fields(s):
    """The state line's `save=state,sub,step,substep,msgX,choiceN,modeN,cardN,shownX` (port_autoplay.c): `shown` is the text on screen."""
    out = {'raw': s.get('save', '') if s else ''}
    for i, p in enumerate(out['raw'].split(',')):
        if i == 0 and p.lstrip('-').isdigit():
            out['state'] = int(p)
        for key in ('shown', 'msg', 'card', 'choice'):
            if p.startswith(key):
                out[key] = p[len(key):]
                break
    return out


def to_world_map_menu(g):
    """--start-mission y02: the briefing (A), Team Make Up opens once; B leaves it to the world map menu (START BATTLE, SAVE, CONFIG)."""
    g.press_until(lambda s: s.scene == 1, 'A', every=40, max_frames=12000, what='Team Make Up of mission 2')
    g.wait(60)
    g.press('B', after=240)
    s = g.state
    if s.scene != 5:
        raise RuntimeError('not at the world map menu (scene %d)' % s.scene)
    return s


def shot(g, shots, name):
    if shots:
        g.shot(os.path.join(shots, name))
        g.wait(3)


def try_save(g, shots, tag, left=()):
    """Z (SAVE), then A on each message until the save flow is idle again (state 0), at most 6 times; on a question whose text id is in
    `left` (the overwrite question 0x644 and the format question 0x63B open with the cancel side selected) LEFT first. Returns the save fields seen on each message, with a shot of each."""
    seen = []
    g.press('Z', after=120)
    for n in range(6):
        f = save_fields(g.state)
        if f.get('state', 0) == 0:
            break
        seen.append(f)
        shot(g, shots, '%s_%d_%s.png' % (tag, n + 1, f.get('shown', 'x')))
        if f.get('shown') in left:
            g.press('LEFT', after=20)
        g.press('A', after=120)
    return seen


def load_from_title(g, shots, tag):
    g.wait_until(lambda s: s.f >= 400, what='the title')
    g.press('START', after=76)
    g.press('DOWN', after=30)
    g.press('A', after=120)
    first = save_fields(g.state)
    shot(g, shots, '%s_1_%s.png' % (tag, first.get('shown', 'x')))
    return first


class Checks:
    def __init__(self):
        self.failed = 0

    def check(self, ok, what):
        print('[check] %s: %s' % ('PASS' if ok else 'FAIL', what))
        if not ok:
            self.failed += 1


def fresh(card):
    shutil.rmtree(card, ignore_errors=True)
    os.makedirs(card)
    return card


def run_save_case(args, chk, tag, prepare, expect_msgs, expect_file, left=(), frames=30000):
    """`prepare(card)` builds the card; the save's messages must include each of `expect_msgs` (hex ids); `expect_file` True/False/None."""
    card = fresh(args.card)
    prepare(card)
    before = {n: os.path.getsize(os.path.join(card_a(card), n)) for n in (os.listdir(card_a(card)) if os.path.isdir(card_a(card)) else [])}
    out = {}

    def script(g):
        to_world_map_menu(g)
        out['seen'] = try_save(g, args.shots, tag, left)
        g.wait(30)
        out['alive'] = g.state is not None and g.state.scene == 5

    run(script, args=['--start-mission', 'y02', '--frames', str(frames)], log_path=os.path.join(args.work, tag + '.log'), card=card)
    msgs = [x.get('shown') for x in out.get('seen', [])]
    print('  %s: messages %s, card results %s' % (tag, msgs, [x.get('card') for x in out.get('seen', [])]))
    chk.check(all(m in msgs for m in expect_msgs), '%s: the game shows %s' % (tag, ', '.join('0x' + m.upper() for m in expect_msgs)))
    chk.check(out.get('alive', False), '%s: the world map menu is back after A, the game runs' % tag)
    data = save_of(card)
    if expect_file is True:
        chk.check(data is not None and len(data) == SAVE_SIZE, '%s: the card holds the save (%s bytes)' % (tag, len(data) if data else None))
    elif expect_file is False:
        chk.check(data is None, '%s: no save file was created' % tag)
    after = {n: os.path.getsize(os.path.join(card_a(card), n)) for n in os.listdir(card_a(card))} if os.path.isdir(card_a(card)) else {}
    others = {n: v for n, v in before.items() if n != SAVE_NAME}
    chk.check(all(after.get(n) == v for n, v in others.items()), '%s: the other files on the card are untouched (%d)' % (tag, len(others)))
    return card, out


def run_load_case(args, chk, tag, prepare, expect_msg, frames=20000):
    card = fresh(args.card)
    prepare(card)
    out = {}

    def script(g):
        out['first'] = load_from_title(g, args.shots, tag)
        g.press('A', after=120)
        out['after'] = g.state.scene if g.state else None
        shot(g, args.shots, tag + '_2_after.png')

    run(script, args=['--frames', str(frames)], log_path=os.path.join(args.work, tag + '.log'), card=card)
    print('  %s: %s' % (tag, out.get('first')))
    chk.check(out.get('first', {}).get('shown') == expect_msg, '%s: the game shows 0x%s' % (tag, expect_msg.upper()))
    chk.check(out.get('after') == 8, '%s: A closes it, the title menu is back' % tag)
    return out


def run_load_delete(args, chk, tag, prepare, frames=20000):
    """LOAD GAME of a damaged file, then Delete (LEFT, A) on the game's question and A on each message until the title menu is back."""
    card = fresh(args.card)
    prepare(card)
    out = {'seen': []}

    def script(g):
        f = load_from_title(g, args.shots, tag)
        out['seen'].append(f.get('shown'))
        g.press('LEFT', after=20)
        g.press('A', after=120)
        for n in range(4):
            f = save_fields(g.state)
            if g.state.scene != 8 or f.get('state', 0) == 0:
                break
            out['seen'].append(f.get('shown'))
            shot(g, args.shots, '%s_%d_%s.png' % (tag, n + 2, f.get('shown', 'x')))
            g.press('A', after=120)
        out['after'] = g.state.scene

    run(script, args=['--frames', str(frames)], log_path=os.path.join(args.work, tag + '.log'), card=card)
    print('  %s: messages %s' % (tag, out['seen']))
    chk.check(save_of(card) is None, '%s: the damaged file is gone from the card' % tag)
    chk.check(out.get('after') == 8, '%s: the title menu is back' % tag)
    return out


def run_newgame_case(args, chk, tag, prepare, expect_msgs, frames=20000):
    """NEW GAME, STORY from the title: the game checks the card first (save_flow_check); A on each of its messages until it is done."""
    card = fresh(args.card)
    prepare(card)
    out = {'seen': []}

    def script(g):
        g.wait_until(lambda s: s.f >= 400, what='the title')
        g.press('START', after=76)
        g.press('A', after=76)
        g.press('A', after=136)
        for n in range(5):
            f = save_fields(g.state)
            if g.state.scene != 8 or f.get('state', 0) == 0:
                break
            out['seen'].append(f.get('shown'))
            shot(g, args.shots, '%s_%d_%s.png' % (tag, n + 1, f.get('shown', 'x')))
            g.press('A', after=120)
        g.wait(60)
        out['scene'] = g.state.scene
        out['save'] = save_fields(g.state).get('raw')
        shot(g, args.shots, tag + '_after.png')

    run(script, args=['--frames', str(frames)], log_path=os.path.join(args.work, tag + '.log'), card=card)
    print('  %s: messages %s, then scene %s save %s' % (tag, out['seen'], out.get('scene'), out.get('save')))
    chk.check(out['seen'] == expect_msgs, '%s: the card check shows %s' % (tag, expect_msgs))
    return out


def run_load_ok(args, chk, tag, prepare, frames=20000):
    """LOAD GAME of a good file: the game's messages, then A until the world map menu (scene 5); returns mission, gold and the GameData CRC."""
    card = fresh(args.card)
    prepare(card)
    out = {}

    def script(g):
        out['first'] = load_from_title(g, args.shots, tag)
        s = g.press_until(lambda s: s.scene == 5, 'A', every=60, max_frames=4000, what='the world map menu after the load')
        g.wait(60)
        s = g.state
        out.update(scene=s.scene, mission=s.get('mission'), gold=s.get('gold'), gd=s.get('gd'))
        shot(g, args.shots, tag + '_2_hub.png')

    run(script, args=['--frames', str(frames)], log_path=os.path.join(args.work, tag + '.log'), card=card)
    print('  %s: first message %s, then %s' % (tag, out.get('first', {}).get('shown'), {k: out.get(k) for k in ('scene', 'mission', 'gold', 'gd')}))
    chk.check(out.get('scene') == 5, '%s: the save loads and the world map menu comes up' % tag)
    return out


def make_v1(v2):
    """A version 1 file (PC builds before the new-monster key table, 2026-10-16) from a version 2 save: the console's roster of 0xB1
    records, the marshals and formations right after it, and in the 0x14 bytes past the payload the host pointers such a build wrote."""
    body = bytearray(v2[0x40:])
    p = body[0x4400:]
    roster, rec = 0x260, 0x14
    v2_marshals = roster + 0xFF * rec
    keep = 3 * 10 * 8 + 10 * 4
    v1 = bytearray(0x1160)
    v1[:roster + 0xB1 * rec] = p[:roster + 0xB1 * rec]
    v1[roster + 0xB1 * rec:0x114C] = p[v2_marshals:v2_marshals + keep]
    v1[0x114C:0x1160] = bytes.fromhex('a0c3b2f6ff7f0000' '40d1b2f6ff7f0000' '01000000')  # two x64 pointers and a count
    x = 0x4C6B
    for i in range(0, 0x1160, 2):
        x ^= struct.unpack_from('<H', v1, i)[0]
    body[0x4400:] = bytes(len(body) - 0x4400)
    body[0x4400:0x4400 + 0x1160] = v1
    struct.pack_into('<HH', body, 0x4200, x, 1)
    return bytes(v2[:0x40]) + bytes(body)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cases', nargs='*')
    ap.add_argument('--list', action='store_true')
    ap.add_argument('--card', default='<scratch>/work/cardedge/card')
    ap.add_argument('--work', default='<scratch>/work/cardedge')
    ap.add_argument('--shots', default='')
    ap.add_argument('--good', default='<scratch>/work/cardedge/good.gci', help='a save made by `save_ok` (written by it)')
    args = ap.parse_args()
    os.makedirs(args.work, exist_ok=True)
    if args.shots:
        os.makedirs(args.shots, exist_ok=True)
    chk = Checks()

    def good():
        return open(args.good, 'rb').read()

    out_store = {}

    def flip(d, at, mask=0xFF):
        return d[:at] + bytes([d[at] ^ mask]) + d[at + 1:]

    def one_block(d):
        h = bytearray(d[:0x40])
        struct.pack_into('>H', h, 0x38, 1)
        return bytes(h) + d[0x40:0x40 + BLOCK]

    def put_save(folder, data):
        os.makedirs(folder, exist_ok=True)
        with open(os.path.join(folder, SAVE_NAME), 'wb') as f:
            f.write(data)

    def case_save_ok():
        card, _ = run_save_case(args, chk, 'save_ok', lambda c: os.makedirs(card_a(c)), ['645', '647'], True)
        data = save_of(card)
        if data:
            shutil.copyfile(os.path.join(card_a(card), SAVE_NAME), args.good)
            chk.check(not os.path.exists(card_b(card)) or not os.listdir(card_b(card)), 'save_ok: nothing is written to slot B')

    def case_tail():
        """R10: the bytes past the payload (the start of ArmySlot[0], host pointers) are zero in the file, and so is the rest of the area."""
        from gci_check import V2_SAVE_SIZE, V2_FILE_SIZE
        d = good()
        tail = d[PAYLOAD + V2_SAVE_SIZE:PAYLOAD + V2_FILE_SIZE]
        chk.check(len(tail) == V2_FILE_SIZE - V2_SAVE_SIZE and not any(tail),
                  'tail: the 0x%X bytes past the payload (0x%X..0x%X) are zero' % (len(tail), V2_SAVE_SIZE, V2_FILE_SIZE))
        chk.check(not any(d[PAYLOAD + V2_FILE_SIZE:]), 'tail: the rest of the 0x1C00-byte area is zero')

    cases = {
        'save_ok': case_save_ok,
        'tail': case_tail,
        # slot B: the game only ever uses channel 0 (SaveCtx.chan, save_ctx_init)
        'slotb_save': lambda: (lambda r: chk.check(save_of(r[0], 'B') == b'B-SENTINEL', 'slotb_save: the file in slot B is untouched'))(
            run_save_case(args, chk, 'slotb_save', lambda c: (os.makedirs(card_a(c)), put_save(card_b(c), b'B-SENTINEL')), ['645', '647'], True)),
        'slotb_load': lambda: run_load_case(args, chk, 'slotb_load', lambda c: (os.makedirs(card_a(c)), put_save(card_b(c), good())), '64d'),
        # a card in slot B only (no slot A folder): the port makes an empty slot A (port_card_ensure_slot_a), so the save goes there
        'slotb_only': lambda: (lambda r: chk.check(save_of(r[0], 'B') == good(), 'slotb_only: the save in slot B is untouched'))(
            run_save_case(args, chk, 'slotb_only', lambda c: put_save(card_b(c), good()), ['645', '647'], True)),
        'slotb_only_load': lambda: run_load_case(args, chk, 'slotb_only_load', lambda c: put_save(card_b(c), good()), '64d'),
        # a full card: too few free blocks, no free directory entry, and the two limits exactly met
        'full_blocks': lambda: run_save_case(args, chk, 'full_blocks', lambda c: fill(card_a(c), [CARD_BLOCKS - 2]), ['641'], False),
        'full_files': lambda: run_save_case(args, chk, 'full_files', lambda c: fill(card_a(c), [1] * MAX_FILES), ['641'], False),
        'edge_blocks': lambda: run_save_case(args, chk, 'edge_blocks', lambda c: fill(card_a(c), [CARD_BLOCKS - 3]), ['645', '647'], True),
        'edge_files': lambda: run_save_case(args, chk, 'edge_files', lambda c: fill(card_a(c), [1] * (MAX_FILES - 1)), ['645', '647'], True),
        'full_overwrite': lambda: run_save_case(args, chk, 'full_overwrite', lambda c: (fill(card_a(c), [CARD_BLOCKS - 3]), put_save(card_a(c), good())),
                                                ['644', '647'], True, left=('644',)),
        'full_load': lambda: run_load_case(args, chk, 'full_load', lambda c: fill(card_a(c), [CARD_BLOCKS - 2]), '64d'),
        'too_many_files': lambda: run_save_case(args, chk, 'too_many_files', lambda c: fill(card_a(c), [1] * (MAX_FILES + 1)), ['63b'], None),
        'too_many_format': lambda: run_save_case(args, chk, 'too_many_format', lambda c: fill(card_a(c), [1] * (MAX_FILES + 1)), ['63b'], None,
                                                 left=('63b',)),
        # loads: a good file, a version 1 file with host pointers past its payload, damaged files, an empty card
        'load_ok': lambda: out_store.update(ok=run_load_ok(args, chk, 'load_ok', lambda c: put_save(card_a(c), good()))),
        'load_v1': lambda: (lambda o: chk.check(not out_store.get('ok') or (o.get('gd'), o.get('mission'), o.get('gold')) ==
                                                (out_store['ok'].get('gd'), out_store['ok'].get('mission'), out_store['ok'].get('gold')),
                                                'load_v1: the same game as the version 2 file (GameData CRC %s, mission, gold)' % o.get('gd')))(
            run_load_ok(args, chk, 'load_v1', lambda c: put_save(card_a(c), make_v1(good())))),
        'load_empty': lambda: run_load_case(args, chk, 'load_empty', lambda c: os.makedirs(card_a(c)), '64d'),
        'load_corrupt': lambda: run_load_case(args, chk, 'load_corrupt', lambda c: put_save(card_a(c), flip(good(), PAYLOAD + 0x300)), '651'),
        'load_delete': lambda: run_load_delete(args, chk, 'load_delete', lambda c: put_save(card_a(c), flip(good(), PAYLOAD + 0x300))),
        'load_truncated': lambda: run_load_case(args, chk, 'load_truncated', lambda c: put_save(card_a(c), good()[:0x2040]), '63c'),
        'load_version': lambda: run_load_case(args, chk, 'load_version', lambda c: put_save(card_a(c), flip(good(), 0x40 + 0x4202, 1)), '651'),
        # NEW GAME's card check (save_flow_check): 0x63A is "GAME PROGRESS CANNOT BE SAVED. START GAME ANYWAY?" (No selected: A goes back)
        'new_empty': lambda: run_newgame_case(args, chk, 'new_empty', lambda c: os.makedirs(card_a(c)), []),
        'new_full': lambda: run_newgame_case(args, chk, 'new_full', lambda c: fill(card_a(c), [CARD_BLOCKS - 2]), ['641', '63a']),
        'new_corrupt': lambda: run_newgame_case(args, chk, 'new_corrupt', lambda c: put_save(card_a(c), flip(good(), PAYLOAD + 0x300)), ['643']),
        'new_truncated': lambda: run_newgame_case(args, chk, 'new_truncated', lambda c: put_save(card_a(c), good()[:0x2040]), ['63c', '63a']),
        'new_too_many': lambda: run_newgame_case(args, chk, 'new_too_many', lambda c: fill(card_a(c), [1] * (MAX_FILES + 1)), ['63b', '63a']),
        # damaged saves
        'corrupt_overwrite': lambda: run_save_case(args, chk, 'corrupt_overwrite',
                                                   lambda c: put_save(card_a(c), flip(good(), PAYLOAD + 0x300)),
                                                   ['644', '647'], True, left=('644',)),
        'truncated_save': lambda: (lambda r: chk.check(len(save_of(r[0]) or b'') == 0x2040, 'truncated_save: the damaged file is left as it was'))(
            run_save_case(args, chk, 'truncated_save', lambda c: put_save(card_a(c), good()[:0x2040]), ['63c'], None)),
        # a well-formed file of the game's name that is too small (1 block): the write and the read go past its end (CARD_RESULT_LIMIT)
        'small_save': lambda: (lambda r: chk.check(len(save_of(r[0]) or b'') == 0x2040, 'small_save: the file is left as it was'))(
            run_save_case(args, chk, 'small_save', lambda c: put_save(card_a(c), one_block(good())), ['644', '648'], None, left=('644',))),
        'small_load': lambda: run_load_case(args, chk, 'small_load', lambda c: put_save(card_a(c), one_block(good())), '64f'),
    }
    if args.list:
        print(' '.join(cases))
        return 0
    for name in args.cases or list(cases):
        print('== %s' % name)
        try:
            cases[name]()
        except Exception as e:  # noqa: BLE001
            chk.check(False, '%s: %s' % (name, e))
    print('[card_flows] %d failed' % chk.failed)
    return 1 if chk.failed else 0


if __name__ == '__main__':
    sys.exit(main())
