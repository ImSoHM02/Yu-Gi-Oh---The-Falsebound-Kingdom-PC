#!/usr/bin/env python3
"""What wins each mission, read from the mission scripts themselves (port/docs/playability.md, "Story runs").

A mission script's main loop (the commands behind the marker of mode 4, up to its skip record) is a list of conditions, each calling a
block. A condition whose block reaches `end_mission result=won` (directly, through gotos, or through the blocks it calls) and never
`result=lost` is a win condition. story_run.py steers the player's teams toward them: a base to capture (`if_base_owner ... owner=player`),
an enemy unit to beat (`if_unit_down side=enemy`), a base to enter (`if_garrison owner=player`).

The scripts are read as text from the toolkit's `fk_script dump` (a separate program, found next to yugioh_fk.exe in the build folder, or
FK_SCRIPT); nothing of the disc is kept in the repository: the dumps go to the run's scratch folder.

    python port/tools/story_goals.py <dump folder>          # prints the goals of every script
"""
import os
import re
import subprocess
import sys

STORY_PREFIX = ['y', 's', 'j']   # GameData.story 0 Yugi, 1 Seto, 2 Joey; mission m is the file <prefix><m + 1:02>.lsc


def parse(path):
    code, labels = [], {}
    in_code = False
    for ln in open(path, encoding='utf-8', errors='replace').read().split('\n'):
        if ln.startswith('.code'):
            in_code = True
            continue
        if not in_code:
            continue
        m = re.match(r'^(L\d+):', ln)
        if m:
            labels[m.group(1)] = len(code)
            continue
        t = ln.split(';')[0].strip()
        if not t:
            continue
        code.append((t.split()[0], dict(re.findall(r'(\w+)=(\S+)', t)), ln))
    return code, labels


def _results(code, labels, i, depth=0, seen=None):
    """The end_mission results a block can reach from command i."""
    seen = set() if seen is None else seen
    res = set()
    while 0 <= i < len(code) and depth < 8:
        if i in seen:
            break
        seen.add(i)
        op, a, _ = code[i]
        if op == 'end_mission':
            res.add(a.get('result'))
            break
        if op in ('return', 'return_all', 'skip'):
            break
        if op == 'goto':
            i = labels.get(a.get('target'), -1)
            continue
        for k in ('taken', 'not_taken', 'win', 'lose'):
            v = a.get(k)
            if v and v.startswith('L') and v in labels:
                res |= _results(code, labels, labels[v], depth + 1, seen)
        i += 1
    return res


def goals_of(path, mixed=None):
    """[(kind, value)]: ('base', n) capture base n; ('unit', n) beat enemy unit n; ('garrison', base) enter that base. A condition whose
    block can end both ways (Y13: beating Joey's unit wins only when Mai's team did it) counts only when no condition leads to a plain win."""
    if mixed is None:
        return goals_of(path, False) or goals_of(path, True)
    code, labels = parse(path)
    starts = [i for i, (op, a, _) in enumerate(code) if op == 'marker' and a.get('mode') == '4']
    out = []
    if not starts:
        return out
    i = starts[0] + 1
    while i < len(code) and code[i][0] != 'skip':
        op, a, _ = code[i]
        t = a.get('taken')
        if t and t in labels:
            r = _results(code, labels, labels[t])
            if 'won' in r and (mixed or 'lost' not in r):
                if op == 'if_base_owner' and a.get('owner') == 'player':
                    out.append(('base', int(a['base'])))
                elif op == 'if_unit_down' and a.get('side') == 'enemy':
                    out.append(('unit', int(a['unit'])))
                elif op == 'if_garrison' and a.get('owner') == 'player':
                    out.append(('garrison', int(a['base'])))
                elif op == 'if_battle_at_base':
                    out.append(('base', int(a['base'])))
                else:
                    out.append((op, 0))
        i += 1
    return out


def required_marshal(path, unit):
    """Y13 "Mai's team defeats Joey": beating enemy unit `unit` wins only when a certain marshal's team fought it, which the script tests
    with `if_battle_between marshal=<id> enemy=<unit>` (a specific marshal, not `any`). Returns that marshal id, or None."""
    code, labels = parse(path)
    for op, a, _ in code:
        if op == 'if_battle_between' and a.get('marshal', 'any') != 'any' and a.get('enemy') == str(unit):
            t = a.get('taken')
            if t in labels:
                i = labels[t]
                block = [c for c in code[i:i + 4]]
                if any(c[0] == 'set_flag' for c in block):
                    return int(a['marshal'], 0)
    return None


def lose_bases(path):
    """Bases whose loss ends the mission: if_base_owner base=n owner=enemy -> a block that ends lost."""
    code, labels = parse(path)
    starts = [i for i, (op, a, _) in enumerate(code) if op == 'marker' and a.get('mode') == '4']
    out = []
    if not starts:
        return out
    i = starts[0] + 1
    while i < len(code) and code[i][0] != 'skip':
        op, a, _ = code[i]
        t = a.get('taken')
        if op == 'if_base_owner' and a.get('owner') == 'enemy' and t in labels and 'lost' in _results(code, labels, labels[t]):
            out.append(int(a['base']))
        i += 1
    return out


def precious_marshals(path):
    """Marshals whose team must not be beaten: `if_unit_down side=player unit=<marshal>` of the main loop calls a block that ends lost
    (Y03: Yugi; S05: Kaiba; J04: Joey). The ids are MapUnit.id (the state line's um0=)."""
    code, labels = parse(path)
    starts = [i for i, (op, a, _) in enumerate(code) if op == 'marker' and a.get('mode') == '4']
    out = []
    if not starts:
        return out
    i = starts[0] + 1
    while i < len(code) and code[i][0] != 'skip':
        op, a, _ = code[i]
        t = a.get('taken')
        if op == 'if_unit_down' and a.get('side') == 'player' and t in labels:
            r = _results(code, labels, labels[t])
            if 'lost' in r and 'won' not in r:
                out.append(int(a['unit'], 0))
        i += 1
    return out


def dump_scripts(fk_script, iso, out_dir):
    """Writes the text of every mission script with the toolkit's fk_script (once per run folder)."""
    if os.path.isdir(out_dir) and len([f for f in os.listdir(out_dir) if f.lower().endswith('.txt')]) >= 56:
        return out_dir
    os.makedirs(out_dir, exist_ok=True)
    subprocess.run([fk_script, 'dump', iso, '--script', 'all', '--no-raw', '-o', out_dir], check=True, stdout=subprocess.DEVNULL)
    return out_dir


def script_path(dump_dir, story, mission):
    want = '%s%02d.txt' % (STORY_PREFIX[story], mission + 1)
    for f in os.listdir(dump_dir):
        if f.lower() == want:
            return os.path.join(dump_dir, f)
    return None


if __name__ == '__main__':
    d = sys.argv[1]
    for f in sorted(os.listdir(d)):
        p = os.path.join(d, f)
        print('%-8s win %-40s lose-bases %s' % (f, goals_of(p), lose_bases(p)))
