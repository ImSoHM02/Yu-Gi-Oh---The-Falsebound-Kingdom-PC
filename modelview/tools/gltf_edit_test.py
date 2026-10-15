#!/usr/bin/env python3
"""Make a visibly modified copy of an fk_modelview glTF export, without Blender (a test input for the importer).

    python gltf_edit_test.py <in.gltf> <out dir> [--tint R,G,B] [--tint-images 0,2] [--scale-prim I:F] [--move-prim I:X,Y,Z]

--tint multiplies the colours of the textures (all, or the listed image indices) by R,G,B (0..2); the image is renamed so the
importer sees a new texture. --scale-prim scales primitive I (in mesh order, counting every primitive of every mesh) by F around
its centre; --move-prim moves it. Positions are edited in the .bin (the copy), so the glTF stays valid. Needs numpy and Pillow.
The output is derived from the user's own disc: keep it private.
"""
import argparse
import json
import os
import shutil

import numpy as np
from PIL import Image


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('gltf')
    ap.add_argument('out')
    ap.add_argument('--tint')
    ap.add_argument('--tint-images')
    ap.add_argument('--scale-prim')
    ap.add_argument('--move-prim')
    a = ap.parse_args()
    src_dir = os.path.dirname(os.path.abspath(a.gltf))
    os.makedirs(a.out, exist_ok=True)
    g = json.load(open(a.gltf, encoding='utf-8'))
    bin_uri = g['buffers'][0]['uri']
    data = bytearray(open(os.path.join(src_dir, bin_uri), 'rb').read())
    for im in g.get('images', []):
        shutil.copy(os.path.join(src_dir, im['uri']), os.path.join(a.out, im['uri']))
    if a.tint:
        t = np.array([float(x) for x in a.tint.split(',')])
        which = None if not a.tint_images else {int(x) for x in a.tint_images.split(',')}
        for i, im in enumerate(g.get('images', [])):
            if which is not None and i not in which:
                continue
            px = np.asarray(Image.open(os.path.join(src_dir, im['uri'])).convert('RGBA')).astype(float)
            px[..., :3] = np.clip(px[..., :3] * t, 0, 255)
            new = 'edited_' + im['uri']
            Image.fromarray(px.astype(np.uint8), 'RGBA').save(os.path.join(a.out, new))
            im['uri'] = new
    prims = [p for m in g['meshes'] for p in m['primitives']]

    def positions(i):
        acc = g['accessors'][prims[i]['attributes']['POSITION']]
        bv = g['bufferViews'][acc['bufferView']]
        off = bv.get('byteOffset', 0) + acc.get('byteOffset', 0)
        arr = np.frombuffer(data, dtype='<f4', count=acc['count'] * 3, offset=off).reshape(-1, 3).copy()
        return acc, off, arr

    def store(acc, off, arr):
        data[off:off + arr.size * 4] = arr.astype('<f4').tobytes()
        acc['min'] = [float(x) for x in arr.min(0)]
        acc['max'] = [float(x) for x in arr.max(0)]

    if a.scale_prim:
        i, f = a.scale_prim.split(':')
        acc, off, arr = positions(int(i))
        c = arr.mean(0)
        store(acc, off, (arr - c) * float(f) + c)
    if a.move_prim:
        i, v = a.move_prim.split(':')
        acc, off, arr = positions(int(i))
        store(acc, off, arr + np.array([float(x) for x in v.split(',')]))
    open(os.path.join(a.out, bin_uri), 'wb').write(data)
    json.dump(g, open(os.path.join(a.out, os.path.basename(a.gltf)), 'w', encoding='utf-8'))
    print('wrote', os.path.join(a.out, os.path.basename(a.gltf)))


if __name__ == '__main__':
    main()
