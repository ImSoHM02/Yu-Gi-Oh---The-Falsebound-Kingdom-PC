"""Align and compare a WAV dump (Dolphin's or the port's) with the independently decoded movie audio.

usage: cmp_ref.py DUMP.wav REF.npy [--from S] [--len S] [--win S]
Aligns a stretch of the reference (movie seconds --from, length --len) inside the dump by FFT cross-correlation, then
prints per-window correlation, gain (dump / ref) and the error against the reference, both channels, over the whole movie.
"""
import sys, wave
import numpy as np


def load(p):
    w = wave.open(p, 'rb')
    return w.getframerate(), np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').reshape(-1, w.getnchannels()).astype(float)


def arg(n, d):
    return float(sys.argv[sys.argv.index(n) + 1]) if n in sys.argv else d


def main():
    rate, dump = load(sys.argv[1])
    ref = np.load(sys.argv[2]).astype(float)
    t0 = arg('--from', 3.0)
    ln = arg('--len', 6.0)
    win = arg('--win', 2.0)
    a0 = int(t0 * 32000)
    n = int(ln * 32000)
    r = ref[a0:a0 + n, 0]
    m = len(dump)
    size = 1 << int(np.ceil(np.log2(m + n)))
    X = np.fft.rfft(dump[:, 0], size)
    Y = np.fft.rfft(r, size)
    cc = np.fft.irfft(X * np.conj(Y), size)[: m - n]
    c2 = np.concatenate([[0], np.cumsum(dump[:, 0] ** 2)])
    energy = (c2[n:m] - c2[: m - n])[: len(cc)]
    norm = cc / np.sqrt(np.maximum(energy, 1.0) * (r ** 2).sum())
    k = int(np.argmax(norm))
    off = k - a0  # dump index = ref index + off (at the reference's rate; Dolphin's clock differs by 0.09 percent)
    print('dump %d Hz %.1f s; best alignment: ref %.3f s = dump %.4f s (offset %d samples), correlation %.5f' % (rate, m / rate, t0, k / rate, off, norm[k]))
    print('per window of the movie: correlation L R | gain (dump / ref) L R | error vs the scaled ref, dB below the signal L R')
    t = 0.0
    total = len(ref) / 32000.0
    while t + win <= total:
        i = int(t * 32000)
        j = int((t + win) * 32000)
        pi = i + off
        pj = j + off
        if pi < 0 or pj > m:
            t += win
            continue
        A = ref[i:j]
        B = dump[pi:pj]
        res = []
        for c in (0, 1):
            a = A[:, c]
            b = B[:, c]
            den = np.sqrt((a ** 2).sum() * (b ** 2).sum())
            cr = (a * b).sum() / den if den > 0 else float('nan')
            g = (a * b).sum() / max((a ** 2).sum(), 1.0)
            e = a * g - b
            snr = 10 * np.log10(max((b ** 2).sum(), 1e-9) / max((e ** 2).sum(), 1e-9))
            res.append((cr, g, snr))
        print('%5.1f s: %.5f %.5f | %.4f %.4f | %.1f %.1f' % (t, res[0][0], res[1][0], res[0][1], res[1][1], res[0][2], res[1][2]))
        t += win


main()
