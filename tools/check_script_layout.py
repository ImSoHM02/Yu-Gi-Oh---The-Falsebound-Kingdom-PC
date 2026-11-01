#!/usr/bin/env python3
"""Checks the mission script opcode table (src/script_layout.c) against the interpreters that read the commands.

The table says which argument bytes of each opcode are 16-bit fields (swapped once at load by file_convert.c). It is
derived from the reads of the two interpreters, and this tool re-derives it mechanically so that a change of either
interpreter cannot silently outdate it:

  * the map interpreter, map_script_step in src/game/map.c (CB_066c(o) byte, CW_066c(o) u16, CS_066c(o) s16 at
    command offset o; CU_066c / CSLOT_066c read bytes 2 and 3; raw `cmd->arg.b[i]` / `arg.w[i]` at 2 + i / 2 + 2 i);
  * the story hub's, hub_script_step in src/game/hub.c (`arg.b[i]`, `arg.w[i]`).

For every `case N:` of the two switches the set of (offset, byte | 16-bit) reads is collected; the union over both
interpreters must equal the table row of N (a field listed as S or W is a 16-bit read; S/W are only distinguished when
the code reads that offset one way only). Opcodes with no read must have no row. Exit status 0 when they agree.

  python tools/check_script_layout.py [--root <repo root>] [-v]
"""
import argparse
import collections
import os
from port_paths import DECOMP_ROOT, PORT_ROOT
import re
import sys


def strip_comments(text):
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    return re.sub(r'//[^\n]*', '', text)


def reads_in(block):
    """(offset, kind) reads of a case body; kind is 'b', 'w' or 's'."""
    reads = collections.defaultdict(set)
    for m in re.finditer(r'\bCB_066c\(\s*(0x[0-9A-Fa-f]+|\d+)\s*\)', block):
        reads[int(m.group(1), 0)].add('b')
    for m in re.finditer(r'\bCW_066c\(\s*(0x[0-9A-Fa-f]+|\d+)\s*\)', block):
        reads[int(m.group(1), 0)].add('w')
    for m in re.finditer(r'\bCS_066c\(\s*(0x[0-9A-Fa-f]+|\d+)\s*\)', block):
        reads[int(m.group(1), 0)].add('s')
    if re.search(r'\bCU_066c\b|\bCSLOT_066c\b', block):
        reads[2].add('b')
        reads[3].add('b')
    for m in re.finditer(r'\barg\.w\[(\d+)\]', block):
        reads[2 + 2 * int(m.group(1))].add('w')
    for m in re.finditer(r'\barg\.b\[(\d+)\]', block):
        reads[2 + int(m.group(1))].add('b')
    return reads


def function_body(lines, signature):
    start = next(i for i, l in enumerate(lines) if l.startswith(signature) and not l.rstrip().endswith(';'))
    end = next(i for i in range(start + 1, len(lines)) if lines[i] == '}')
    return lines[start:end + 1]


def split_cases(body):
    cases = collections.OrderedDict()
    cur = None
    for line in body:
        m = re.match(r'^    case (0x[0-9A-Fa-f]+|-?\d+):', line)
        if m:
            cur = int(m.group(1), 0)
            cases.setdefault(cur, [])
        elif re.match(r'^    default:', line):
            cur = None
        if cur is not None:
            cases[cur].append(line)
    return cases


def interpreter_reads(root):
    result = collections.defaultdict(lambda: collections.defaultdict(set))
    sources = (
        ('src/game/map.c', 'void map_script_step(void)'),
        ('src/game/hub.c', 'void hub_script_step(void)'),
    )
    for rel, sig in sources:
        with open(os.path.join(root, rel), encoding='utf-8', errors='replace') as f:
            lines = strip_comments(f.read()).split('\n')
        for op, case_lines in split_cases(function_body(lines, sig)).items():
            for off, kinds in reads_in('\n'.join(case_lines)).items():
                result[op][off] |= kinds
    return result


def table_rows(root):
    path = os.path.join(str(PORT_ROOT), 'src/script_layout.c')
    with open(path, encoding='utf-8') as f:
        text = strip_comments(f.read())
    rows = {}
    for m in re.finditer(r'\bOP\(\s*(\d+)\s*,\s*(\d+)\s*,((?:[^()]|\([^()]*\))*)\)', text):
        op, extra, body = int(m.group(1)), int(m.group(2)), m.group(3)
        fields = {}
        for f in re.finditer(r'\bF\(\s*([BWS])\s*,\s*(\d+)\s*,\s*(\w+)\s*\)', body):
            fields[int(f.group(2))] = (f.group(1), f.group(3))
        rows[op] = (extra, fields)
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--root', default=str(DECOMP_ROOT), help='decomp checkout (default: the decomp/ submodule)')
    ap.add_argument('-v', '--verbose', action='store_true')
    args = ap.parse_args()
    root = os.path.abspath(args.root)

    reads = interpreter_reads(root)
    rows = table_rows(root)
    problems = []

    # The marker (kind 0x4C) mode: case 0x4C6B reads arg.w[0] in both interpreters.
    marker = reads.get(0x4C6B, {})
    if dict(marker) != {2: {'w'}}:
        problems.append('marker (case 0x4C6B) reads %r, the layer converts one u16 at offset 2' % dict(marker))

    ops = sorted(set(o for o in reads if 0 <= o < 256) | set(rows))
    nfields = 0
    for op in ops:
        got = reads.get(op, {})
        extra, fields = rows.get(op, (0, {}))
        nfields += len(fields)
        for off in sorted(set(got) | set(fields)):
            kinds = got.get(off)
            row = fields.get(off)
            if kinds is None:
                problems.append('op %d offset %d: in the table (%s) but no interpreter reads it' % (op, off, row[0]))
            elif row is None:
                problems.append('op %d offset %d: read as %s by an interpreter but not in the table' % (op, off, '/'.join(sorted(kinds))))
            else:
                wide = bool(kinds & {'w', 's'})
                if (row[0] == 'B') == wide:
                    problems.append('op %d offset %d: table says %s, interpreters read %s' % (op, off, row[0], '/'.join(sorted(kinds))))
                elif row[0] == 'S' and kinds == {'w'}:
                    problems.append('op %d offset %d: table says S (s16), interpreters read it as u16 only' % (op, off))
                elif row[0] == 'W' and kinds == {'s'}:
                    problems.append('op %d offset %d: table says W (u16), interpreters read it as s16 only' % (op, off))
        # No byte may be part of two fields, and no offset may be read both as a byte and as a 16-bit value.
        covered = {}
        for off, kinds in sorted(got.items()):
            if 'b' in kinds and kinds & {'w', 's'}:
                problems.append('op %d offset %d: read both as a byte and as a 16-bit value' % (op, off))
            for b in range(off, off + (1 if kinds == {'b'} else 2)):
                if b in covered and covered[b] != off:
                    problems.append('op %d: the field at offset %d overlaps the one at offset %d (byte %d)' % (op, off, covered[b], b))
                covered[b] = off
        if got:
            top = max(got)
            need = max(0, (top - 15 + 15) // 16)  # records beyond the first that the reads reach
            if need != extra:
                problems.append('op %d: reads reach offset %d, so %d extra record(s); the table says %d' % (op, top, need, extra))
        if args.verbose:
            print('op %3d %s' % (op, ' '.join('%s%d' % (fields[o][0].lower(), o) for o in sorted(fields)) or '-'))

    for p in problems:
        print('MISMATCH:', p)
    if problems:
        print('%d mismatch(es)' % len(problems))
        return 1
    print('OK: %d opcode rows (%d fields) agree with the reads of map_script_step and hub_script_step' % (len(rows), nfields))
    return 0


if __name__ == '__main__':
    sys.exit(main())
