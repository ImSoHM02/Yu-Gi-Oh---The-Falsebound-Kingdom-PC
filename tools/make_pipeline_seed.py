#!/usr/bin/env python3
"""Regenerates the PC port's starter pipeline cache listing (data/pipeline_seed.txt; docs/pipeline-seed.md).

    python tools/make_pipeline_seed.py --exe <build dir>/yugioh_fk.exe --work <scratch dir>/gen [--runs boot,gallery,debug,...]
        [--jobs 3] [--out data/pipeline_seed.txt] [--disc <iso>]

Every run starts the game with an empty shader cache of its own (PORT_CACHE_DIR=<work>/<run>/cache), its own card and settings folders,
windowed on the second monitor and muted, and lets Aurora record the pipelines the run draws with. The caches are then merged into the
listing in the order of the runs (the start-up runs first, so the title's pipelines are warmed first), and the growth of the union per
run is printed (how coverage saturates). Nothing but GX pipeline state goes into the listing (pipeline_seed.py).

Runs (all by default):
  boot       the opening movie, the title and the title's battle demo (no input, unpaced)
  gallery    the effect gallery over all 233 modules inside the battle demo (PORT_FX_GALLERY)
  gallery2   the gallery again with the effects aimed the other way (the enemy side's monsters act), another seed
  debug      the game's own debug menu (--debug-menu, autoplay): PREVIEW of arenas 0-18 with both armies at each time of day (0-3),
             TEAM-EDIT and CHALLENGE (the card menus)
  yugi       Yugi's story from NEW GAME to the ending (story_run.py, cheats on, Y15 with --assist 14:1): cut-scenes, hub, every map and
             its battles at the times of day the missions reach, the card save screens
  seto       Seto's story the same way
  joey       Joey's story, started through the mission select (--jump)

Tried and left out (0 new pipelines over the runs above, 2026-10-30): every cut-scene of the debug menu's EVENT row, and five
--start-mission maps without input.

Rerun it whenever the Aurora pin changes or the renderer adds pipeline state (docs/pipeline-seed.md, "Regenerating").
"""
import argparse
import concurrent.futures
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from port_paths import DECOMP_ROOT, PORT_ROOT  # noqa: E402
REPO = str(PORT_ROOT)
import pipeline_seed  # noqa: E402

DEFAULT_DISC = next((p for p in (os.path.join(r, 'game', 'Yu-Gi-Oh! - The Forbidden Kingdom.iso') for r in (REPO, str(DECOMP_ROOT)))
                     if os.path.exists(p)), os.path.join(REPO, 'game', 'Yu-Gi-Oh! - The Forbidden Kingdom.iso'))
if not os.path.isfile(DEFAULT_DISC):  # no game/ folder here: --disc or YUGIOH_DISC must give it
    DEFAULT_DISC = None
POSITIONS = ['2080,100', '2500,300', '2300,200', '2900,500']
ALL_RUNS = ['boot', 'gallery', 'gallery2', 'debug', 'yugi', 'seto', 'joey']


class Ctx:
    def __init__(self, a):
        self.exe = os.path.abspath(a.exe)
        self.disc = a.disc
        self.work = os.path.abspath(a.work)
        self.backend = a.backend


def run_dir(ctx, name, fresh=True):
    d = os.path.join(ctx.work, name)
    if fresh and os.path.isdir(d):
        shutil.rmtree(d)
    for sub in ('cache', 'card', 'user'):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    return d


def base_env(d, pos):
    env = dict(os.environ)
    for k in list(env):
        if k.startswith('PORT_FX_GALLERY') or k in ('PORT_SEED', 'PORT_START_MISSION', 'PORT_DEBUG_MENU'):
            del env[k]
    env.update({'PORT_WINDOW_POS': pos, 'PORT_CACHE_DIR': os.path.join(d, 'cache'), 'PORT_DATA_DIR': os.path.join(d, 'user'),
                'PORT_SETTINGS': os.path.join(d, 'user', 'yugioh_fk.ini'), 'PORT_TURBO': '1',
                'PORT_PIPELINE_SEED': '0',  # the build's own seed stays out: record what the run draws with
                # the window opens without taking focus from the user's foreground app (SDL reads both hints from the environment)
                'SDL_WINDOW_ACTIVATE_WHEN_SHOWN': '0', 'SDL_WINDOW_ACTIVATE_WHEN_RAISED': '0'})
    return env


def game(ctx, d, env, args, timeout):
    cmd = [ctx.exe, '--disc', ctx.disc, '--card-dir', os.path.join(d, 'card'), '--mute', '--windowed', '--log-every', '600']
    if ctx.backend:
        cmd += ['--gpu-backend', ctx.backend]
    cmd += args
    t0 = time.time()
    with open(os.path.join(d, 'log.txt'), 'w', encoding='utf-8', errors='replace') as log:
        p = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=os.path.dirname(ctx.exe))
        try:
            code = p.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            p.kill()  # our own process only (its PID)
            p.wait()
            code = 'timeout'
    return code, time.time() - t0


# ---------------------------------------------------------------------------------------------------------------------------------
# The runs. Each returns a short note; the cache is <dir>/cache/pipeline_cache.db.
# ---------------------------------------------------------------------------------------------------------------------------------
def run_boot(ctx, d, pos):
    code, secs = game(ctx, d, base_env(d, pos), ['--frames', '12000'], 1800)
    return f'exit {code}, {secs:.0f} s'


def run_gallery(ctx, d, pos, args='100,1', seed='5'):
    env = base_env(d, pos)
    env.update({'PORT_FX_GALLERY': os.path.join(d, 'shots'), 'PORT_FX_GALLERY_ARGS': args, 'PORT_SEED': seed,
                'PORT_FX_GALLERY_SHOTS': '12'})
    os.makedirs(env['PORT_FX_GALLERY'], exist_ok=True)
    code, secs = game(ctx, d, env, ['--frames', '200000'], 5400)
    log = open(os.path.join(d, 'log.txt'), encoding='utf-8', errors='replace').read()
    return f'exit {code}, {secs:.0f} s, {log.count("[fxgallery]")} gallery lines'


def run_gallery2(ctx, d, pos):
    return run_gallery(ctx, d, pos, args='1,100', seed='11')


def autoplay_game(ctx, d, pos, args, env_extra=None):
    import autoplay
    env = base_env(d, pos)
    if env_extra:
        env.update(env_extra)
    a = ['--disc', ctx.disc, '--card-dir', os.path.join(d, 'card'), '--mute', '--windowed', '--autoplay', '--log-every', '100000']
    if ctx.backend:
        a += ['--gpu-backend', ctx.backend]
    a += list(args)
    return autoplay.Game(ctx.exe, a, env, os.path.join(d, 'log.txt'))


def dbg(s):
    v = s.ints('dbg')
    return (v[0], v[1], v[2:]) if len(v) >= 18 else (None, None, None)


def dbg_row(g, row):
    for _ in range(64):
        r = dbg(g.state)[0]
        if r == row:
            return
        g.press('DOWN' if row > r else 'UP', hold=2, after=2)
    raise RuntimeError(f'debug menu: cannot reach row {row}')


def dbg_set(g, row, val):
    dbg_row(g, row)
    for _ in range(400):
        v = dbg(g.state)[2][row]
        if v == val:
            return
        g.press('CX=127' if val > v else 'CX=-127', hold=2, after=2)
    raise RuntimeError(f'debug menu: row {row} does not reach {val}')


def in_menu(s):
    return s is not None and s.scene == -1 and s.get('dbg') is not None


def run_debug(ctx, d, pos):
    g = autoplay_game(ctx, d, pos, ['--debug-menu', '--movie-file', 'none'])
    done = []
    try:
        g.wait_until(in_menu, max_frames=3000, what='the debug menu')
        g.wait(30)
        dbg_set(g, 4, 0)  # ROUTE, story 0: every marshal gets his start units (R held), the enemy is set up
        g.press('R A', hold=4, after=30)
        for t in (0, 1, 2, 3):
            dbg_set(g, 7, t)  # TIME
            g.press('A', hold=4, after=10)
            for arena in range(19):  # 19 (the empty arena) hangs on PC on the way in (known-issues.md, 2026-10-30): left out
                dbg_set(g, 0, arena)  # PREVIEW: the arena and both armies at that time of day
                g.press('A', hold=4)
                g.wait_until(lambda s: s.scene == 0, max_frames=600, what=f'PREVIEW {arena}')
                g.wait(120)
                g.press_until(in_menu, 'START', every=20, max_frames=1200, what='back from PREVIEW')
                g.wait(10)
            done.append(f'time {t}: previews 0-18')
        for row, name in ((1, 'TEAM-EDIT'), (2, 'CHALLENGE')):  # the card menus: in, look around, back with B
            dbg_set(g, row, 0)
            g.press('A', hold=4)
            g.wait_until(lambda s: s.scene != -1, max_frames=600, what=name)
            g.wait(200)
            for b in ('RIGHT', 'DOWN', 'A', 'DOWN', 'A'):
                g.press(b, hold=3, after=40)
            g.press_until(in_menu, 'B', every=30, max_frames=3000, what=f'back from {name}')
            done.append(name)
    except (RuntimeError, TimeoutError) as ex:
        done.append(f'stopped: {ex}')
    finally:
        if not g.finished:
            g.quit()
    return ', '.join(done)


def story(ctx, d, pos, args):
    """story_run.py (playability.md, "Story runs"): every mission of a story in its own process, cheats on, with this run's cache."""
    env = base_env(d, pos)
    env['YUGIOH_EXE'] = ctx.exe
    env['YUGIOH_DISC'] = ctx.disc
    cmd = [sys.executable, os.path.join(HERE, 'story_run.py'), '--out', os.path.join(d, 'story')] + args
    t0 = time.time()
    with open(os.path.join(d, 'story_run.txt'), 'w', encoding='utf-8', errors='replace') as log:
        try:
            code = subprocess.call(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, timeout=10800)
        except subprocess.TimeoutExpired:
            code = 'timeout'
    lines = [x for x in open(os.path.join(d, 'story_run.txt'), encoding='utf-8', errors='replace') if x.startswith('[story_run] s')]
    won = sum(1 for x in lines if ': won' in x)
    return f'story_run exit {code}, {won} missions won of {len(lines)} processes, {time.time() - t0:.0f} s'


def run_yugi(ctx, d, pos):
    return story(ctx, d, pos, ['--story', '0', '--assist', '14:1'])  # Y15 needs the assist (known-issues.md)


def run_seto(ctx, d, pos):
    return story(ctx, d, pos, ['--story', '1'])


def run_joey(ctx, d, pos):
    return story(ctx, d, pos, ['--story', '2', '--jump'])  # Joey through the mission select (no clear-data save needed)


RUNNERS = {'boot': run_boot, 'gallery': run_gallery, 'gallery2': run_gallery2, 'debug': run_debug, 'yugi': run_yugi, 'seto': run_seto,
           'joey': run_joey}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--exe', required=True)
    ap.add_argument('--work', required=True, help='scratch folder: one sub-folder per run (deleted and remade)')
    ap.add_argument('--disc', default=os.environ.get('YUGIOH_DISC', DEFAULT_DISC))
    ap.add_argument('--runs', default=','.join(ALL_RUNS))
    ap.add_argument('--jobs', type=int, default=3, help='runs at the same time (each its own window and cache)')
    ap.add_argument('--backend', default='', help='--gpu-backend for every run (the listing does not depend on it)')
    ap.add_argument('--gx-enum', help="GXEnum.h of the pinned Aurora (default: <exe folder>/_deps/aurora-src/include/dolphin/gx/GXEnum.h)")
    ap.add_argument('--out', default=os.path.join(REPO, 'data', 'pipeline_seed.txt'))
    ap.add_argument('--merge-only', action='store_true', help='do not run the game; merge the caches already in --work')
    a = ap.parse_args()
    if not a.disc:
        ap.error('--disc (or YUGIOH_DISC) is required: no game/ folder holds the disc image')
    ctx = Ctx(a)
    gx_enum = a.gx_enum or os.path.join(os.path.dirname(ctx.exe), '_deps', 'aurora-src', 'include', 'dolphin', 'gx', 'GXEnum.h')
    if not os.path.isfile(gx_enum):
        raise SystemExit(f'{gx_enum} not found: pass --gx-enum')
    runs = [r for r in a.runs.split(',') if r]
    for r in runs:
        if r not in RUNNERS:
            raise SystemExit(f'unknown run {r!r} (known: {", ".join(ALL_RUNS)})')

    if not a.merge_only:
        notes = {}
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, a.jobs)) as ex:
            futs = {}
            for i, r in enumerate(runs):
                d = run_dir(ctx, r)
                futs[ex.submit(RUNNERS[r], ctx, d, POSITIONS[i % len(POSITIONS)])] = r
            for f in concurrent.futures.as_completed(futs):
                r = futs[f]
                try:
                    notes[r] = f.result()
                except Exception as e:  # a run that breaks still leaves its cache
                    notes[r] = f'failed: {e!r}'
                print(f'[{r}] {notes[r]}', flush=True)

    dbs = []
    for r in runs:
        db = os.path.join(ctx.work, r, 'cache', 'pipeline_cache.db')
        if os.path.isfile(db):
            dbs.append(db)
        else:
            print(f'[{r}] no pipeline_cache.db', flush=True)
    union = set()
    for r, db in zip([r for r in runs if os.path.isfile(os.path.join(ctx.work, r, 'cache', 'pipeline_cache.db'))], dbs):
        keys = {(t, h) for t, h, _, _, _ in pipeline_seed.read_db(db)}
        new = len(keys - union)
        union |= keys
        print(f'{r:9s} {len(keys):5d} pipelines, {new:5d} new, union {len(union)}')
    note = 'Runs (in warm-up order): ' + ', '.join(runs)
    pipeline_seed.main(['listing'] + dbs + ['--gx-enum', gx_enum, '--note', note, '-o', a.out])
    return 0


if __name__ == '__main__':
    sys.exit(main())
