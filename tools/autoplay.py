#!/usr/bin/env python3
"""A controller for `yugioh_fk.exe --autoplay` (docs/playability.md, "Autoplay"): plays the game from its state, one pad status per frame.

The game prints one state line per game frame ("@S f=123 scene=6 ..."), waits for the answer ("PAD A START LX=100"), and runs the frame.
This module starts the game, reads the lines, and gives scripts a synchronous API: `ctl.step(pad)` sends the pad for the current frame
and returns the next frame's state. Dev tool: nothing in a normal run reads stdin.

    from autoplay import Game, run
    def script(g):
        s = g.state                      # the first frame
        s = g.wait_until(lambda s: s.scene == 8, max_frames=2000)
        g.press('START')                 # a press: down for 4 frames, then released
        ...
    run(script, args=['--frames', '20000'])

The paths of the disc and the build are taken from the caller or the environment (YUGIOH_DISC, YUGIOH_EXE; a run stops with a message
when neither gives them); the memory card folder from the caller, YUGIOH_CARD_DIR or a scratch folder under the system's temp folder
(scratch_dir). A run is always unpaced (PORT_TURBO=1) and muted.
"""
import os
import queue
import re
import subprocess
import sys
import tempfile
import threading
import time

def scratch_dir(*parts):
    """A scratch folder of the test tools under the system's temp folder (never the user's own card or settings)."""
    return os.path.join(tempfile.gettempdir(), 'yugioh_fk_tests', *parts)


def env_path(var, what):
    """The path in the environment variable `var`; stops with a message when it is not set (no built-in default)."""
    value = os.environ.get(var)
    if not value:
        raise SystemExit(f'{var} is not set: give {what}')
    return value


def default_exe():
    return env_path('YUGIOH_EXE', 'the yugioh_fk executable to run')


def default_disc():
    return env_path('YUGIOH_DISC', 'your GYFEA4 disc image')


DEFAULT_CARD = scratch_dir('card')


class State:
    """One @S line: key=value tokens. Lists are comma-separated, positions colon-separated."""

    def __init__(self, line):
        self.raw = line.strip()
        self.kv = {}
        for tok in self.raw.split()[1:]:
            if '=' in tok:
                k, v = tok.split('=', 1)
                self.kv[k] = v
        self.f = int(self.kv.get('f', -1))
        self.scene = int(self.kv.get('scene', -1))

    def __getitem__(self, key):
        return self.kv[key]

    def get(self, key, default=None):
        return self.kv.get(key, default)

    def ints(self, key, default=()):
        v = self.kv.get(key)
        if v is None or v == '':
            return list(default)
        return [int(x) for x in re.split(r'[,./:]', v) if x != '' and re.fullmatch(r'-?\d+', x)]

    def floats(self, key, default=()):
        v = self.kv.get(key)
        if v is None or v == '':
            return list(default)
        return [float(x) for x in v.split(',')]

    def __getattr__(self, name):
        if name in ('kv', 'raw'):
            raise AttributeError(name)
        if name in self.kv:
            return self.kv[name]
        raise AttributeError(name)

    # decoded fields used by the scripts
    @property
    def map_mode(self):
        return self.ints('map')[0] if 'map' in self.kv else -1

    @property
    def map_phase(self):
        return self.ints('map')[1] if 'map' in self.kv else -1

    @property
    def ptr(self):
        return tuple(self.floats('ptr')) if 'ptr' in self.kv else (0.0, 0.0)

    def unit(self, side, i):
        """(flags, x, z, base) of a map unit."""
        v = self.kv.get('u%d' % side)
        if not v:
            return None
        f, x, z, b = v.split(',')[i].split(':')
        return int(f, 16), float(x), float(z), int(b)

    def node_owners(self):
        return self.ints('nodeown')

    def node_pos(self):
        v = self.kv.get('nodepos', '')
        return [tuple(float(c) for c in p.split(':')) for p in v.split(',') if p]


class Game:
    def __init__(self, exe, args, env, log_path):
        self.log = open(log_path, 'w', encoding='utf-8', errors='replace')
        self.proc = subprocess.Popen([exe] + args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
                                     cwd=os.path.dirname(exe))
        self.q = queue.Queue()
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()
        self.pending = []  # extra lines to send before the PAD line
        self.terrain = None  # the last "@T" answer of a TERRAIN request (story_path.py)
        self.roster = None   # the last "@R" answer of a ROSTER request
        self.state = None
        self.frames = 0
        self.finished = False
        self.state = self.next_state()

    def _read(self):
        for raw in self.proc.stdout:
            line = raw.decode('utf-8', errors='replace')
            self.q.put(line)
        self.q.put(None)

    def next_state(self, timeout=120.0):
        """Reads game output until the next state line; everything else goes to the log."""
        deadline = time.time() + timeout
        while True:
            try:
                line = self.q.get(timeout=max(0.1, deadline - time.time()))
            except queue.Empty:
                if time.time() > deadline:
                    raise TimeoutError('no state line from the game for %.0f s' % timeout)
                continue
            if line is None:
                self.finished = True
                self.log.flush()
                return None
            if line.startswith('@T '):
                self.terrain = line[3:].strip()      # the answer to TERRAIN (not written to the log: 16 KB)
                continue
            if line.startswith('@R'):
                self.roster = line[2:].strip()       # the answer to ROSTER
            self.log.write(line)
            if line.startswith('@S '):
                self.state = State(line)
                return self.state
            if 'CRASH' in line or 'ABORT' in line or '[autoplay]' in line:
                print(line.rstrip(), file=sys.stderr)

    def send(self, pad=''):
        lines = self.pending
        self.pending = []
        lines.append('PAD ' + pad)
        try:
            self.proc.stdin.write(('\n'.join(lines) + '\n').encode())
            self.proc.stdin.flush()
        except (BrokenPipeError, OSError):
            self.finished = True

    def step(self, pad=''):
        """The pad for the current frame; returns the state of the next one (None when the game has ended)."""
        self.send(pad)
        self.frames += 1
        return self.next_state()

    # ---- the mouse (docs/mouse.md): injected through Aurora's input router, taken with the next frame's PAD line -----------
    def mouse(self, x, y):
        """The mouse goes to a point of the game's view space: x -320..320 across the 4:3 picture (wider on a widescreen display), y 240
        at the top and -240 at the bottom."""
        self.pending.append('MOUSE %g %g' % (x, y))

    def mouse_pm(self, x, y):
        """The mouse goes to a point of the window in thousandths (0..1000 across and down)."""
        self.pending.append('MOUSEPM %d %d' % (x, y))

    def mbtn(self, button, down):
        """A mouse button goes down (1) or up (0): 1 left, 2 middle, 3 right."""
        self.pending.append('MBTN %d %d' % (button, 1 if down else 0))

    def click(self, button=1, hold=2, after=0):
        """A click: the button is down for `hold` frames, then `after` frames of nothing."""
        self.mbtn(button, True)
        s = self.step('')
        for _ in range(max(0, hold - 1)):
            s = self.step('')
        self.mbtn(button, False)
        s = self.step('')
        return self.hold('', after) if after else s

    def wheel(self, notches):
        """The wheel turns: positive is away from the user (zoom in)."""
        self.pending.append('WHEEL %g' % notches)

    # ---- helpers ------------------------------------------------------------------------------------------------------
    def shot(self, path):
        self.pending.append('SHOT ' + path)

    def say(self, text):
        self.pending.append('LOG ' + text)

    def hold(self, pad, frames):
        s = self.state
        for _ in range(frames):
            s = self.step(pad)
            if s is None:
                break
        return s

    def wait(self, frames, pad=''):
        return self.hold(pad, frames)

    def press(self, buttons, hold=4, after=0):
        """Press (down for `hold` frames), then `after` frames of nothing. `buttons` is "A" or "A START" or "A LX=100"."""
        self.hold(buttons, hold)
        return self.hold('', after) if after else self.state

    def wait_until(self, cond, pad='', max_frames=20000, what=''):
        s = self.state
        for _ in range(max_frames):
            if s is None:
                raise RuntimeError('the game ended while waiting for %s' % (what or 'a condition'))
            if cond(s):
                return s
            s = self.step(pad)
        raise TimeoutError('gave up after %d frames waiting for %s (frame %d, scene %d)' % (max_frames, what or 'a condition', self.state.f if self.state else -1, self.state.scene if self.state else -1))

    def press_until(self, cond, buttons='A', every=30, hold=4, max_frames=20000, what=''):
        """Presses `buttons` every `every` frames until `cond(state)` holds."""
        s = self.state
        n = 0
        for _ in range(max_frames):
            if s is None:
                raise RuntimeError('the game ended while waiting for %s' % (what or 'a condition'))
            if cond(s):
                return s
            pad = buttons if (n % every) < hold else ''
            s = self.step(pad)
            n += 1
        raise TimeoutError('gave up after %d frames pressing %s until %s (frame %d, scene %d)' % (max_frames, buttons, what or 'a condition', self.state.f, self.state.scene))

    def quit(self):
        self.pending.append('QUIT')
        self.send('')
        try:
            self.proc.wait(timeout=60)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        # what the game printed after the last state line (its summary lines) goes to the log too
        while True:
            try:
                line = self.q.get(timeout=1.0)
            except queue.Empty:
                break
            if line is None:
                break
            self.log.write(line)
        self.log.flush()


def start(args=(), log_path=None, env_extra=None, movie='none', iso=None, exe=None, card=None):
    exe = exe or default_exe()
    iso = iso or default_disc()
    card = card or os.environ.get('YUGIOH_CARD_DIR', DEFAULT_CARD)
    env = dict(os.environ)
    env['PORT_TURBO'] = '1'
    env.setdefault('PORT_WINDOW_POS', '2080,100')
    if env_extra:
        env.update(env_extra)
    log_path = log_path or os.path.join(os.environ.get('TEMP', '.'), 'autoplay.log')
    # a settings file of the run's own (YUGIOH_SETTINGS, else a file beside the card folder): never the user's yugioh_fk.ini next to the exe
    env.setdefault('PORT_SETTINGS', os.environ.get('YUGIOH_SETTINGS', os.path.join(card.rstrip('/\\') + '_settings', 'yugioh_fk.ini')))
    os.makedirs(os.path.dirname(env['PORT_SETTINGS']), exist_ok=True)
    a = ['--disc', iso, '--card-dir', card, '--mute', '--windowed', '--autoplay', '--log-every', '100000']
    if movie:
        a += ['--movie-file', movie]
    a += list(args)
    return Game(exe, a, env, log_path)


def run(script, args=(), log_path=None, env_extra=None, movie='none', **kw):
    g = start(args, log_path, env_extra, movie, **kw)
    try:
        script(g)
    finally:
        if not g.finished:
            g.quit()
    return g


if __name__ == '__main__':
    print(__doc__)
