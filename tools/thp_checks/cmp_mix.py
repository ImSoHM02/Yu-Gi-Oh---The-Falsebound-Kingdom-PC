"""Mix check: the port's movie + jingle region minus the independent movie decode must equal the jingle that an AX-only run
(no movie) renders.

usage: cmp_mix.py PORT_IDLE.wav PORT_T10_S REF.npy JINGLE_ONLY.wav
  PORT_T10_S: the dump time at which the movie's second 10 lies (cmp_ref.py prints it as the best alignment)
"""
import sys, wave
import numpy as np


def load(p):
    w = wave.open(p, 'rb')
    return w.getframerate(), np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').reshape(-1, w.getnchannels()).astype(float)


def main():
    rp, p = load(sys.argv[1])
    t10 = float(sys.argv[2])
    ref = np.load(sys.argv[3]).astype(float)
    rj, j = load(sys.argv[4])
    t0, t1 = 24.5, 30.0
    n = int((t1 - t0) * 32000)
    a = int((t10 + (t0 - 10.0)) * rp)
    seg = p[a:a + n]
    r = ref[int(t0 * 32000):int(t0 * 32000) + n]
    res = seg - r
    print('residual RMS %.1f dBFS' % (20 * np.log10(np.sqrt((res[:, 0] ** 2).mean()) / 32768)))
    # find the residual's start inside the jingle-only dump
    m = len(j)
    x = res[int(1.0 * 32000):int(3.0 * 32000), 0]
    size = 1 << int(np.ceil(np.log2(m + len(x))))
    X = np.fft.rfft(j[:, 0], size)
    Y = np.fft.rfft(x, size)
    cc = np.fft.irfft(X * np.conj(Y), size)[: m - len(x)]
    c2 = np.concatenate([[0], np.cumsum(j[:, 0] ** 2)])
    en = (c2[len(x):m] - c2[: m - len(x)])[: len(cc)]
    norm = cc / np.sqrt(np.maximum(en, 1.0) * max((x ** 2).sum(), 1.0))
    k = int(np.argmax(norm))
    start = k - int(1.0 * 32000)
    print('jingle-only dump position of the residual start: %d samples (%.4f s); correlation %.5f' % (start, start / 32000.0, norm[k]))
    lo = max(0, -start)
    B = j[start + lo:start + lo + len(res) - lo]
    A = res[lo:lo + len(B)]
    for c in (0, 1):
        a_ = A[:, c]
        b_ = B[:, c]
        cr = (a_ * b_).sum() / np.sqrt((a_ ** 2).sum() * (b_ ** 2).sum())
        g = (b_ * a_).sum() / (b_ ** 2).sum()
        e = a_ - b_ * g
        print('  channel %d: correlation %.6f, gain (residual / jingle) %.5f, error %.1f dB below the signal, max diff %.0f LSB' % (
            c, cr, g, 10 * np.log10((a_ ** 2).sum() / max((e ** 2).sum(), 1e-9)), np.abs(a_ - b_).max()))


main()
