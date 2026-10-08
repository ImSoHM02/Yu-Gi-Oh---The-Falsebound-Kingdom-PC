"""Compare screenshots of the port with the same movie frame decoded by ffmpeg (an independent THP/JPEG decoder).

usage: [FFMPEG=<path>] cmp_frames.py MOVIE.thp SHOT_DIR LOG   (LOG: a run log with "[port] screenshot <path>: ok (movie frame N of M)" lines)
Writes ffmpeg's frames next to the shots as ref_<N>.png and prints PSNR (per channel mean) after bringing the shot to 640x480.
"""
import os, re, subprocess, sys
import numpy as np
from PIL import Image

FFMPEG = os.environ.get('FFMPEG', 'ffmpeg')  # an independent THP/MJPEG decoder


def main():
    movie, shots, log = sys.argv[1:4]
    out = []
    for line in open(log, errors='replace'):
        m = re.search(r'screenshot (\S+): ok \(movie frame (\d+) of', line)
        if m:
            out.append((m.group(1), int(m.group(2))))
    for path, n in out:
        ref = os.path.join(os.path.dirname(path), 'ref_%d.png' % n)
        if not os.path.exists(ref):
            subprocess.run([FFMPEG, '-v', 'error', '-y', '-i', movie, '-vf', 'select=eq(n\\,%d)' % n, '-vsync', '0', '-frames:v', '1', ref], check=True)
        a = Image.open(path).convert('RGB')
        b = Image.open(ref).convert('RGB')
        a_small = a.resize((640, 480), Image.BOX)
        x = np.asarray(a_small).astype(float)
        y = np.asarray(b).astype(float)
        mse = ((x - y) ** 2).mean(axis=(0, 1))
        psnr = 10 * np.log10(255.0 ** 2 / np.maximum(mse, 1e-9))
        mean_diff = (x - y).mean(axis=(0, 1))
        print('movie frame %4d: shot %dx%d -> 640x480, PSNR R %.1f G %.1f B %.1f dB, mean signed diff R %+.2f G %+.2f B %+.2f' % (
            n, a.size[0], a.size[1], psnr[0], psnr[1], psnr[2], mean_diff[0], mean_diff[1], mean_diff[2]))


main()
