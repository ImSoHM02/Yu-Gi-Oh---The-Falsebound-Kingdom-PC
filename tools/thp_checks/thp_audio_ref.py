"""Independent decode of a THP file's audio (DSP-ADPCM), written from the THP and DSP-ADPCM formats, not from the port or Aurora.

usage: thp_audio_ref.py FILE.thp OUT.npy [max_frames]
Writes an int16 array of shape (samples, 2): column 0 = the record's first channel (its "left"), column 1 = its second, which is the
order of a WAV dump of the port or of Dolphin (the AI buffer holds the pair right first; see port/docs/audio.md, "THP").
"""
import struct, sys
import numpy as np


def decode_channel(data, n, coef, yn1, yn2):
    out = np.zeros(n, dtype=np.int16)
    pos = 0
    nib = 0
    pred = scale = 0
    for i in range(n):
        if nib % 16 == 0:
            h = data[pos]
            pos += 1
            pred = (h >> 4) & 7
            scale = h & 15
            nib += 2
        b = data[pos]
        if nib & 1:
            s = b & 15
            pos += 1
        else:
            s = b >> 4
        nib += 1
        if s >= 8:
            s -= 16
        c0, c1 = coef[pred]
        acc = c1 * yn2 + c0 * yn1 + s * (1 << scale) * 2048
        v = (acc * 32 + 0x8000)
        v = max(-2 ** 31, min(2 ** 31 - 1, v))
        v = v >> 16
        v = ((v + 32768) & 0xFFFF) - 32768
        out[i] = v
        yn2 = yn1
        yn1 = v
    return out


def main():
    path, outp = sys.argv[1], sys.argv[2]
    maxf = int(sys.argv[3]) if len(sys.argv) > 3 else 10 ** 9
    d = open(path, 'rb').read()
    (ver, maxbuf, maxaud, fps, nfr, firstsz, datasz, compoff, offsoff, firstoff, lastoff) = struct.unpack('>IIIfIIIIIII', d[4:0x30])
    ncomp = struct.unpack('>I', d[compoff:compoff + 4])[0]
    kinds = list(d[compoff + 4:compoff + 4 + ncomp])
    off = firstoff
    size = firstsz
    chans = []
    for f in range(min(nfr, maxf)):
        sizes = struct.unpack('>%dI' % ncomp, d[off + 8:off + 8 + 4 * ncomp])
        pos = off + 8 + 4 * ncomp
        for k, kind in enumerate(kinds):
            if kind == 1:
                a = d[pos:pos + sizes[k]]
                nextch, ns = struct.unpack('>II', a[:8])
                lc = [struct.unpack('>hh', a[8 + 4 * i:12 + 4 * i]) for i in range(8)]
                rc = [struct.unpack('>hh', a[40 + 4 * i:44 + 4 * i]) for i in range(8)]
                ly1, ly2, ry1, ry2 = struct.unpack('>hhhh', a[72:80])
                body = a[80:]
                l = decode_channel(body, ns, lc, ly1, ly2)
                r = decode_channel(body[nextch:], ns, rc, ry1, ry2) if nextch else l
                chans.append((l, r))
            pos += sizes[k]
        nxt = struct.unpack('>I', d[off:off + 4])[0]
        off += size
        size = nxt
    L = np.concatenate([c[0] for c in chans])
    R = np.concatenate([c[1] for c in chans])
    np.save(outp, np.stack([L, R], axis=1))
    print('frames', len(chans), 'samples', len(L), 'seconds', len(L) / 32000.0)


main()
