#!/usr/bin/env python3
"""A glitch bot replay on the console, in Dolphin (port/docs/glitchbot.md, "PC and console"): the same pad per frame and the HSD_Rand state
logged every frame, to compare with the PC's trace.

    gb_dolphin.py run.fkr --name N [--seconds S] [--frames F] [--speed 0] [--dump K [--dump-range A-B]]

Dolphin is started only through the guard launcher of the main checkout (build/cw/worker_tools/dolphin_userdir/launch.ps1: scratch user
folder, render window on monitor 2, muted, stopped by PID); `--speed 0` runs it unthrottled (emulated time is unchanged). The patches
are Dolphin [OnFrame] memory writes in the scratch folder's GameSettings/GYFEA4.ini, nothing is written to the disc image:

  * the RNG logger of lane GLITCH1: dbg_nop3 (0x8009D9A4, called once a frame by main) branches to a cave that counts the frame and calls
    OSReport("RNG <HSD seed> <libc next> <retraces> <frame>"); Dolphin's HLE prints it into Logs/dolphin.log;
  * the pad: the `bl PADRead` of HSD_PadRenewRawStatus (0x8007D07C) calls a cave that runs PADRead and then writes port 0's status from a
    table of (first frame, end frame, value, period/hold) entries keyed by the same frame counter: the frame number the PC's autoplay
    state line calls `f` (the counter has counted the frames before this one). Port 0's status is always written (buttons, main stick,
    no error), so the emulated controller is never read. A replay's frames become entries: runs of one pad, and periodic presses
    (A every 30 frames) as one entry each.

The replay must not use mouse, cheat or stick-free extras: only PAD buttons and LX/LY (other lines are refused).
"""
import argparse
import glob
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

import gb_common as gb

MAIN = os.environ.get('GLITCHBOT_MAIN') or re.sub(r'[\\/]\.claude[\\/]worktrees[\\/].*$', '', gb.ROOT)
LAUNCHER = os.path.join(MAIN, 'build', 'cw', 'worker_tools', 'dolphin_userdir')
AS = os.path.join(MAIN, 'build', 'binutils', 'powerpc-eabi-as.exe')
OBJCOPY = os.path.join(MAIN, 'build', 'binutils', 'powerpc-eabi-objcopy.exe')

LOG_CAVE = 0x80002A00
PAD_CAVE = 0x80002B00
FMT = 0x80002E00
COUNTER = 0x80002E80
PADV = 0x80002E84            # the pad value the cave wrote last (logged with the RNG line)
PADN = 0x80002E88            # how many times the pad cave ran
TABLE = 0x80001800          # up to PAD_CAVE's region start below LOG_CAVE: 0x1200 bytes, 288 entries of 16 bytes
TABLE_END = 0x80002A00
HOOK_FRAME = 0x8009D9A4      # dbg_nop3: blr
HOOK_PAD = 0x8007D07C        # HSD_PadRenewRawStatus: bl PADRead
PADREAD = 0x8003DD94
OSREPORT = 0x80032B74
VIGETRETRACE = 0x8003CDC0
BUTTONS = {'LEFT': 0x0001, 'RIGHT': 0x0002, 'DOWN': 0x0004, 'UP': 0x0008, 'Z': 0x0010, 'R': 0x0020, 'L': 0x0040, 'A': 0x0100,
           'B': 0x0200, 'X': 0x0400, 'Y': 0x0800, 'START': 0x1000}

LOG_ASM = r'''
    stwu r1, -0x20(r1)
    mflr r0
    stw r0, 0x24(r1)
    stw r31, 0x1C(r1)
    CALL 0x%(retrace)08X
    mr r31, r3
    lis r12, 0x8000
    ori r12, r12, 0x%(counter)04X
    lwz r7, 0(r12)
    addi r7, r7, 1
    stw r7, 0(r12)
    lis r4, 0x8028
    lwz r4, 0x49B8(r4)
    lis r5, 0x8028
    lwz r5, 0x4700(r5)
    mr r6, r31
    lis r12, 0x8000
    lwz r9, 0x%(padv)04X(r12)
    lis r12, 0x801C
    lbz r8, -0x42D7(r12)
    slwi r8, r8, 24
    lis r12, 0x801D
    lbz r10, 0x10B1(r12)
    slwi r10, r10, 16
    or r8, r8, r10
    lis r12, 0x8019
    lbz r10, 0x5F87(r12)
    slwi r10, r10, 8
    or r8, r8, r10
    lis r3, 0x8000
    ori r3, r3, 0x%(fmt)04X
    crclr 6
    CALL 0x%(osreport)08X
    lwz r31, 0x1C(r1)
    lwz r0, 0x24(r1)
    mtlr r0
    addi r1, r1, 0x20
    blr
'''

# r31 = the PADStatus array, r30 = PADRead's result, r5 = frame, r6 = table entry
PAD_ASM = r'''
    stwu r1, -0x20(r1)
    mflr r0
    stw r0, 0x24(r1)
    stw r31, 0x1C(r1)
    stw r30, 0x18(r1)
    mr r31, r3
    CALL 0x%(padread)08X
    mr r30, r3
    lis r12, 0x8000
    ori r12, r12, 0x%(counter)04X
    lwz r5, 0(r12)
    lis r6, 0x%(table_hi)04X
    ori r6, r6, 0x%(table_lo)04X
    li r9, 0
loop:
    lwz r7, 0(r6)
    cmpwi r7, -1
    beq apply
    cmplw r5, r7
    blt next
    lwz r8, 4(r6)
    cmplw r5, r8
    bge next
    lhz r10, 12(r6)
    cmpwi r10, 0
    beq hit
    subf r11, r7, r5
    divwu r12, r11, r10
    mullw r12, r12, r10
    subf r11, r12, r11
    lhz r10, 14(r6)
    cmplw r11, r10
    bge next
hit:
    lwz r9, 8(r6)
    b apply
next:
    addi r6, r6, 16
    b loop
apply:
    lis r12, 0x8000
    stw r9, 0x%(padv)04X(r12)
    lwz r10, 0x%(padn)04X(r12)
    addi r10, r10, 1
    stw r10, 0x%(padn)04X(r12)
    srwi r10, r9, 16
    sth r10, 0(r31)
    srwi r10, r9, 8
    stb r10, 2(r31)
    stb r9, 3(r31)
    li r10, 0
    stb r10, 4(r31)
    stb r10, 5(r31)
    stb r10, 6(r31)
    stb r10, 7(r31)
    stb r10, 8(r31)
    stb r10, 9(r31)
    stb r10, 10(r31)
    mr r3, r30
    lwz r30, 0x18(r1)
    lwz r31, 0x1C(r1)
    lwz r0, 0x24(r1)
    mtlr r0
    addi r1, r1, 0x20
    blr
'''


def assemble(src):
    d = tempfile.mkdtemp(prefix='gbasm_')
    try:
        s, o, b = (os.path.join(d, n) for n in ('c.s', 'c.o', 'c.bin'))
        open(s, 'w').write('.macro CALL addr\n    lis r12, \\addr@h\n    ori r12, r12, \\addr@l\n    mtctr r12\n    bctrl\n.endm\n' + src)
        subprocess.check_call([AS, '-mgekko', '-mregnames', '-o', o, s])
        subprocess.check_call([OBJCOPY, '-O', 'binary', '-j', '.text', o, b])
        data = open(b, 'rb').read()
    finally:
        shutil.rmtree(d, ignore_errors=True)
    return [struct.unpack('>I', data[i:i + 4])[0] for i in range(0, len(data), 4)]


def pad_value(pad):
    v, lx, ly = 0, 0, 0
    for tok in pad.split():
        if '=' in tok:
            k, n = tok.split('=', 1)
            if k.upper() == 'LX':
                lx = max(-127, min(127, int(n)))
            elif k.upper() == 'LY':
                ly = max(-127, min(127, int(n)))
            else:
                raise SystemExit('the console replay takes only buttons, LX and LY: %s' % tok)
        else:
            if tok.upper() not in BUTTONS:
                raise SystemExit('unknown button %s' % tok)
            v |= BUTTONS[tok.upper()]
    return (v << 16) | ((lx & 0xFF) << 8) | (ly & 0xFF)


def entries(tape):
    """[(start, end, value, period, hold)] covering every frame with a non-neutral pad; periodic runs folded."""
    vals = []
    for pad, cmds in tape:
        if cmds:
            raise SystemExit('the console replay cannot send %s' % (cmds,))
        vals.append(pad_value(pad))
    runs = []   # (start, length, value) of non-zero runs
    i = 0
    while i < len(vals):
        if vals[i]:
            j = i
            while j < len(vals) and vals[j] == vals[i]:
                j += 1
            runs.append((i, j - i, vals[i]))
            i = j
        else:
            i += 1
    out = []
    k = 0
    while k < len(runs):
        s, n, v = runs[k]
        # fold a chain of equal runs at a fixed period into one periodic entry
        m = k + 1
        if m < len(runs) and runs[m][1] == n and runs[m][2] == v:
            per = runs[m][0] - s
            while m < len(runs) and runs[m][1] == n and runs[m][2] == v and runs[m][0] - runs[m - 1][0] == per:
                m += 1
        if m - k >= 3:
            per = runs[k + 1][0] - s
            out.append((s, runs[m - 1][0] + n, v, per, n))
            k = m
        else:
            out.append((s, s + n, v, 0, 0))
            k += 1
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('replay')
    ap.add_argument('--name', required=True)
    ap.add_argument('--seconds', type=int, default=300)
    ap.add_argument('--frames', type=int, help='only the first F frames of the replay')
    ap.add_argument('--speed', default='0', help='Dolphin EmulationSpeed (0 = unthrottled, 1 = real time)')
    ap.add_argument('--dump', type=int, default=0, help='keep every N-th Dolphin frame dump (in-app frame dumps, PNG) in the out folder')
    ap.add_argument('--dump-range', help='A-B: keep only the dumps numbered A..B (Dolphin counts every presented frame from power-on)')
    a = ap.parse_args()
    dlo, dhi = (int(v) for v in a.dump_range.split('-')) if a.dump_range else (0, 1 << 62)
    meta, tape = gb.load_replay(a.replay)
    if meta.get('movie') != 'on':
        print('note: the replay was recorded without the opening movie; the console always plays it')
    if a.frames:
        tape = tape[:a.frames]
    ents = entries(tape)
    cap = (TABLE_END - TABLE) // 16 - 1
    if len(ents) > cap:
        raise SystemExit('%d pad entries, the table holds %d' % (len(ents), cap))
    work = os.path.join(gb.DEFAULT_WORK, 'dol')
    tplroot, scratch, out = (os.path.join(work, p + a.name) for p in ('tpl_', 'run_', 'out_'))
    for d in (tplroot, scratch, out):
        shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(LAUNCHER, tplroot, ignore=shutil.ignore_patterns('run*', '*.png', '*.txt'))
    tpl = os.path.join(tplroot, 'template')
    os.makedirs(out)
    p = os.path.join(tpl, 'Config', 'Dolphin.ini')
    s = open(p, newline='').read()
    s = re.sub(r'EmulationSpeed = [0-9.]+', 'EmulationSpeed = %s' % a.speed, s)
    if a.dump:
        s += '\n[Movie]\nDumpFrames = True\nDumpFramesSilent = True\n'
    open(p, 'w', newline='').write(s)
    if a.dump:
        p = os.path.join(tpl, 'Config', 'GFX.ini')
        g = open(p, newline='').read()
        g = re.sub(r'\[Settings\]\r?\n', '[Settings]\nDumpFramesAsImages = True\nFrameDumpsResolutionType = 2\n', g, count=1)
        open(p, 'w', newline='').write(g)
    open(os.path.join(tpl, 'Config', 'Logger.ini'), 'w', newline='\n').write(
        '[Logs]\nOSREPORT = True\nOSREPORT_HLE = True\n[Options]\nVerbosity = 4\nWriteToFile = True\nWriteToConsole = False\nWriteToWindow = False\n')
    os.makedirs(os.path.join(tpl, 'Maps'), exist_ok=True)
    open(os.path.join(tpl, 'Maps', 'GYFEA4.map'), 'w', newline='\n').write(
        '.text section layout\n  %08x %06x %08x 0 OSReport\n' % (OSREPORT, 0x80, OSREPORT))
    patches = []
    words = assemble(LOG_ASM % {'retrace': VIGETRETRACE, 'counter': COUNTER & 0xFFFF, 'fmt': FMT & 0xFFFF, 'osreport': OSREPORT,
                            'padv': PADV & 0xFFFF, 'padn': PADN & 0xFFFF})
    patches += [(LOG_CAVE + 4 * n, w) for n, w in enumerate(words)]
    pw = assemble(PAD_ASM % {'padread': PADREAD, 'counter': COUNTER & 0xFFFF, 'table_hi': TABLE >> 16, 'table_lo': TABLE & 0xFFFF,
                       'padv': PADV & 0xFFFF, 'padn': PADN & 0xFFFF})
    if PAD_CAVE + 4 * len(pw) > FMT:
        raise SystemExit('pad cave too long')
    patches += [(PAD_CAVE + 4 * n, w) for n, w in enumerate(pw)]
    fmt = b'RNG %08x %08x %u %u %08x %08x\n\0'
    fmt += b'\0' * (-len(fmt) % 4)
    patches += [(FMT + n, struct.unpack('>I', fmt[n:n + 4])[0]) for n in range(0, len(fmt), 4)]
    for n, (st, en, v, per, hold) in enumerate(ents):
        base = TABLE + 16 * n
        patches += [(base, st), (base + 4, en), (base + 8, v), (base + 12, (per << 16) | hold)]
    patches.append((TABLE + 16 * len(ents), 0xFFFFFFFF))
    patches.append((HOOK_FRAME, 0x48000000 | ((LOG_CAVE - HOOK_FRAME) & 0x03FFFFFC)))
    patches.append((HOOK_PAD, 0x48000001 | ((PAD_CAVE - HOOK_PAD) & 0x03FFFFFC)))
    os.makedirs(os.path.join(tpl, 'GameSettings'), exist_ok=True)
    with open(os.path.join(tpl, 'GameSettings', 'GYFEA4.ini'), 'w', newline='\n') as f:
        f.write('[OnFrame]\n$Glitchbot\n')
        for addr, w in patches:
            f.write('0x%08X:dword:0x%08X\n' % (addr, w))
        f.write('[OnFrame_Enabled]\n$Glitchbot\n')
    print('%d pad entries, %d patch words; Dolphin for %d s' % (len(ents), len(patches), a.seconds), flush=True)
    log = os.path.join(out, 'launch_log.txt')
    cmd = ['powershell.exe', '-NoProfile', '-File', os.path.join(tplroot, 'launch.ps1'), '-Scratch', scratch, '-Iso', gb.default_iso(),
           '-Seconds', str(a.seconds), '-Log', log]
    t0 = time.time()
    proc = subprocess.Popen(cmd)
    frames_dir = os.path.join(scratch, 'Dump', 'Frames')

    def sweep(final):
        fs = sorted(glob.glob(os.path.join(frames_dir, 'framedump_*.png')))
        for f in (fs if final else fs[:-2]):
            n = int(re.search(r'framedump_(\d+)', f).group(1))
            try:
                if a.dump and n % a.dump == 0 and dlo <= n <= dhi:
                    shutil.move(f, os.path.join(out, 'd%06d.png' % n))
                else:
                    os.remove(f)
            except OSError:
                pass
    while proc.poll() is None:
        time.sleep(0.5)
        if a.dump:
            sweep(False)
    if a.dump:
        sweep(True)
    for lp in glob.glob(os.path.join(scratch, 'Logs', '*.log')):
        shutil.copy(lp, out)
    rows = []
    for l in open(os.path.join(out, 'dolphin.log'), errors='replace'):
        m = re.search(r'RNG ([0-9a-f]{8}) ([0-9a-f]{8}) (\d+) (\d+) ([0-9a-f]{8}) ([0-9a-f]{8})', l)
        if m:
            st = int(m.group(5), 16)
            scene = (st >> 24) - 256 if st >> 31 else st >> 24
            rows.append((int(m.group(4)) - 1, m.group(1), int(m.group(3)), scene, (st >> 16) & 0xFF, (st >> 8) & 0xFF, m.group(6)))
    # frame, HSD_Rand state, retraces, g_sys.cur_scene, title state, the hub script pc (low byte), the pad value the cave wrote last
    with open(os.path.join(out, 'console.trace'), 'w', newline='\n') as f:
        for r in rows:
            f.write('%d %s %d %d %d %d %s\n' % r)
    print('%d frames logged in %.0f s: %s' % (len(rows), time.time() - t0, os.path.join(out, 'console.trace')))
    shutil.rmtree(tplroot, ignore_errors=True)


if __name__ == '__main__':
    main()
