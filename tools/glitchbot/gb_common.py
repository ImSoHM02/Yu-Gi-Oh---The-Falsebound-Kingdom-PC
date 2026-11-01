#!/usr/bin/env python3
"""Shared parts of the glitch bot (docs/glitchbot.md): starting the game under --autoplay in a scratch folder, recording every line
the controller sends per frame, the replay file format, and the per-frame trace that the determinism check compares.

Nothing here touches the game's state beyond the pad and the documented autoplay commands (CHEAT, MOUSE...): a replay is the list of
lines a controller sent, frame by frame, from the process start.
"""
import hashlib
import json
import os
import re
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))   # port/tools: autoplay.py
import autoplay  # noqa: E402

from port_paths import DECOMP_ROOT, PORT_ROOT  # noqa: E402
ROOT = str(DECOMP_ROOT)       # the decomp checkout: its tools/ (rng_predict.py) and, in a worktree, the main checkout's game/
DEFAULT_EXE = os.environ.get('GLITCHBOT_EXE', '<scratch>/review5/yugioh_fk.exe')
DEFAULT_WORK = os.environ.get('GLITCHBOT_WORK', '<scratch>/work/glitch2')


def default_iso():
    """The user's disc: YUGIOH_DISC, else the first .iso in the main checkout's game/ folder (worktrees share it)."""
    if os.environ.get('YUGIOH_DISC'):
        return os.environ['YUGIOH_DISC']
    cands = [os.path.join(str(PORT_ROOT), 'game'), os.path.join(ROOT, 'game')]
    m = re.search(r'^(.*?)[\\/]\.claude[\\/]worktrees[\\/]', ROOT)
    if m:
        cands.append(os.path.join(m.group(1), 'game'))
    for d in cands:
        if os.path.isdir(d):
            for n in sorted(os.listdir(d)):
                if n.lower().endswith('.iso'):
                    return os.path.join(d, n)
    raise SystemExit('no disc image: set YUGIOH_DISC')


# Lines a controller can send that change nothing in the game (they are not part of a replay).
READ_ONLY = ('SHOT', 'LOG', 'TERRAIN', 'ROSTER', 'QUIT', 'FF')


class RecGame(autoplay.Game):
    """autoplay.Game that keeps every frame's input: self.tape[i] = (pad, (commands...)) for the i-th frame answered."""

    def __init__(self, *a, **kw):
        self.tape = []
        self.trace = []
        super().__init__(*a, **kw)

    def next_state(self, timeout=180.0):
        s = super().next_state(timeout)
        if s is not None:
            self.trace.append(trace_row(s))
        return s

    def send(self, pad=''):
        cmds = tuple(c for c in self.pending if c.split(' ', 1)[0].upper() not in READ_ONLY)
        self.tape.append((pad.strip(), cmds))
        super().send(pad)


def scratch(name, card_from=None, work=None):
    """A fresh run folder <work>/runs/<name>/ with its own card, settings, mods and crash folders. card_from: a card folder copied in."""
    d = os.path.join(work or DEFAULT_WORK, 'runs', name)
    shutil.rmtree(d, ignore_errors=True)
    for sub in ('settings', 'mods', 'crash'):
        os.makedirs(os.path.join(d, sub))
    if card_from:
        shutil.copytree(card_from, os.path.join(d, 'card'))
    else:
        os.makedirs(os.path.join(d, 'card'))
    return d


def start(name, args=(), card_from=None, movie='none', exe=None, iso=None, work=None, frames=3000000, turbo=True):
    """Starts yugioh_fk.exe --autoplay in a fresh scratch folder; returns the RecGame (unpaced, muted, windowed at 2080,100)."""
    d = scratch(name, card_from, work)
    settings = os.path.join(d, 'settings', 'yugioh_fk.ini')
    env = dict(os.environ)
    env['PORT_TURBO'] = '1' if turbo else '0'   # unpaced, or paced at 60 retraces a second (the host timing check)
    env['PORT_WINDOW_POS'] = os.environ.get('GLITCHBOT_WINDOW_POS', '2080,100')
    env['PORT_SETTINGS'] = settings
    env['PORT_CRASH_DIR'] = os.path.join(d, 'crash')
    exe = exe or DEFAULT_EXE
    a = ['--disc', iso or default_iso(), '--card-dir', os.path.join(d, 'card'), '--settings', settings,
         '--mods-dir', os.path.join(d, 'mods'), '--mute', '--windowed', '--autoplay', '--log-every', '100000', '--frames', str(frames)]
    if movie:
        a += ['--movie-file', movie]
    a += list(args)
    g = RecGame(exe, a, env, os.path.join(d, 'log.txt'))
    g.run_dir = d
    return g


# ---- the per-frame trace -----------------------------------------------------------------------------------------------------

# Fields left out of the state digest: none are expected to vary between runs of the same input; the list exists so that a field
# found to vary (host timing) can be named here with the reason. Kept empty while every field replays exactly (glitchbot.md).
VOLATILE = ()


def digest(s):
    toks = [t for t in s.raw.split()[1:] if t.split('=', 1)[0] not in VOLATILE]
    return hashlib.md5(' '.join(toks).encode()).hexdigest()[:12]


def trace_row(s):
    rng = s.get('rng', '0,0').split(',')
    return {'f': s.f, 'scene': s.scene, 'rng': rng[0], 'ret': int(rng[1]) if len(rng) > 1 else 0, 'gd': s.get('gd', ''),
            'h': digest(s)}


# ---- the replay file ---------------------------------------------------------------------------------------------------------
#
#   FKREPLAY 1
#   meta {"args": [...], "card": "<folder or null>", "movie": "none", "clamp": "sdk", "note": "..."}
#   <count> <TAB> <pad> <TAB> <command>|<command>...      one line per run of identical frames (commands only on a run of 1)
#
# "clamp" is the stick clamp the game gave the tape's injected sticks (docs/input.md, "The stick clamp"): "sdk" (the console's,
# the game's default since 2026-10-31) for tapes recorded since; a tape without it was recorded with Aurora's rescaling clamp and is
# replayed with --scripted-clamp aurora, so that it still gives its recording's trace.

CLAMP = 'sdk'


def replay_args(meta):
    """The game arguments of a replay: its own, and --scripted-clamp aurora for a tape recorded before 2026-10-31 (no "clamp")."""
    a = list(meta.get('args', []))
    if meta.get('clamp', 'aurora') != 'sdk':
        a += ['--scripted-clamp', 'aurora']
    return a


def save_replay(path, tape, meta):
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('FKREPLAY 1\n')
        f.write('meta %s\n' % json.dumps(meta, sort_keys=True))
        i = 0
        while i < len(tape):
            pad, cmds = tape[i]
            n = 1
            if not cmds:
                while i + n < len(tape) and tape[i + n] == (pad, ()):
                    n += 1
            f.write('%d\t%s\t%s\n' % (n, pad, '|'.join(cmds)))
            i += n


def load_replay(path):
    lines = open(path, encoding='utf-8').read().splitlines()
    if not lines or lines[0].strip() != 'FKREPLAY 1':
        raise SystemExit('%s: not a glitch bot replay' % path)
    meta = json.loads(lines[1][5:])
    tape = []
    for l in lines[2:]:
        if not l.strip() or l.startswith('#'):
            continue
        n, pad, cmds = (l.split('\t') + ['', ''])[:3]
        cmds = tuple(c for c in cmds.split('|') if c)
        tape.extend([(pad, cmds)] * int(n))
    return meta, tape


def play_tape(g, tape, on_state=None):
    """Sends a recorded tape frame by frame; on_state(state) after each frame. Returns the last state."""
    s = g.state
    for pad, cmds in tape:
        if s is None:
            break
        g.pending.extend(cmds)
        s = g.step(pad)
        if on_state and s is not None:
            on_state(s)
    return s


def save_trace(path, trace):
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        for r in trace:
            f.write('%d %d %s %d %s %s\n' % (r['f'], r['scene'], r['rng'], r['ret'], r['gd'], r['h']))


def load_trace(path):
    out = []
    for l in open(path, encoding='utf-8'):
        p = l.split()
        out.append({'f': int(p[0]), 'scene': int(p[1]), 'rng': p[2], 'ret': int(p[3]), 'gd': p[4], 'h': p[5]})
    return out


def rng_of(s):
    r = s.get('rng', '0,0').split(',')
    return int(r[0], 16), int(r[1])
