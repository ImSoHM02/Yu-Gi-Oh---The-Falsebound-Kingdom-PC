#!/usr/bin/env python3
"""Builds test mods from the user's own disc image (never commit the output: it is game content).

The mod loader (port/docs/mods.md) takes loose files; this script makes some out of the disc's own files so that the in-game
proof can show them working: a monster's model record copied over another monster's, one picture over another, a whole file
that is larger than the original, and a file edited in place. It reads the plain GameCube disc image (.iso) directly; a
compressed image (rvz) is not supported: extract its files with the usual tools and pass the folder as --files instead of --disc.

  make_test_mod.py --disc <iso> --out <mods dir> modelswap --from 1 --to 184
  make_test_mod.py --disc <iso> --out <mods dir> pictureswap --from 1 --to 2
  make_test_mod.py --disc <iso> --out <mods dir> movie            # fka_trial.thp over fka_opmv.thp (a 7x larger file)
  make_test_mod.py --disc <iso> --out <mods dir> texture          # Texture/SYSTEM.MRG with its title picture damaged
  make_test_mod.py --disc <iso> --out <mods dir> all
  make_test_mod.py --disc <iso> list                              # the disc's files

Record numbers are the table indices of port/docs/mods.md (the monster id for MONSTER.MRG and PICTURE.MRG).
"""
import argparse
import os
import struct
import sys
from pathlib import Path


class Disc:
    """A plain GameCube disc image: the file system table and file reads."""

    def __init__(self, path):
        self.f = open(path, "rb")
        self.f.seek(0x420)
        self.dol, self.fst_off, self.fst_size = struct.unpack(">III", self.f.read(12))
        self.f.seek(self.fst_off)
        fst = self.f.read(self.fst_size)
        count = struct.unpack(">I", fst[8:12])[0]
        names = fst[count * 12:]

        def name_at(off):
            end = names.index(b"\0", off)
            return names[off:end].decode("latin-1")

        self.files = {}   # lower case path -> (path, offset, length)
        stack = [("", count)]
        i = 1
        while i < count:
            while stack and i >= stack[-1][1]:
                stack.pop()
            flags_name, a, b = struct.unpack(">III", fst[i * 12:i * 12 + 12])
            is_dir = flags_name >> 24
            nm = name_at(flags_name & 0xFFFFFF)
            if is_dir:
                stack.append((stack[-1][0] + nm + "/", b))
            else:
                p = stack[-1][0] + nm
                self.files[p.lower()] = (p, a, b)
            i += 1

    def find(self, path):
        return self.files[path.lower()]

    def read(self, path, offset=0, length=None):
        _, off, size = self.find(path)
        if length is None:
            length = size - offset
        self.f.seek(off + offset)
        return self.f.read(length)

    def copy_to(self, path, dest):
        _, off, size = self.find(path)
        self.f.seek(off)
        with open(dest, "wb") as o:
            left = size
            while left:
                chunk = self.f.read(min(left, 1 << 22))
                o.write(chunk)
                left -= len(chunk)


class Tree:
    """The same interface over a folder of extracted disc files (orig/GYFEA4/files)."""

    def __init__(self, root):
        self.root = Path(root)
        self.files = {}
        for p in self.root.rglob("*"):
            if p.is_file():
                rel = p.relative_to(self.root).as_posix()
                self.files[rel.lower()] = (rel, 0, p.stat().st_size)

    def find(self, path):
        return self.files[path.lower()]

    def read(self, path, offset=0, length=None):
        rel, _, size = self.find(path)
        with open(self.root / rel, "rb") as f:
            f.seek(offset)
            return f.read(size - offset if length is None else length)

    def copy_to(self, path, dest):
        rel, _, _ = self.find(path)
        with open(self.root / rel, "rb") as src, open(dest, "wb") as o:
            while True:
                chunk = src.read(1 << 22)
                if not chunk:
                    break
                o.write(chunk)


def write(out: Path, rel: str, data: bytes, quiet=False):
    p = out / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_bytes(data)
    if not quiet:
        print(f"  {rel}: {len(data)} bytes")


def mod_ini(out: Path, name, description):
    (out).mkdir(parents=True, exist_ok=True)
    (out / "mod.ini").write_text(f"name = {name}\nauthor = make_test_mod.py\nversion = 1.0\ndescription = {description}\n")


def cmd_modelswap(d: Disc, out: Path, src: int, dst: int):
    """MONSTER.MRG record `dst` becomes a copy of record `src`: the slot of monster `dst` draws monster `src`'s model."""
    rec = d.read("Model/MONSTER.MRG", src << 19, 0x80000)
    size = struct.unpack(">I", rec[:4])[0]   # the archive's first word is its own size; the rest of the record is padding
    mod = out / f"modelswap_{src}_over_{dst}"
    mod_ini(mod, f"Model swap {src} over {dst}", f"The model of monster {dst} is monster {src}'s (MONSTER.MRG record {dst}).")
    write(mod / "files", f"Model/MONSTER.MRG/{dst:03d}.dat", rec[:size])


def cmd_pictureswap(d: Disc, out: Path, src: int, dst: int):
    rec = d.read("Texture/PICTURE.MRG", src * 0x1240, 0x1240)
    mod = out / f"pictureswap_{src}_over_{dst}"
    mod_ini(mod, f"Picture swap {src} over {dst}", f"The card picture of monster {dst} is monster {src}'s (PICTURE.MRG record {dst}).")
    write(mod / "files", f"Texture/PICTURE.MRG/{dst:03d}.tpl", rec)


def cmd_movie(d: Disc, out: Path):
    """Movie/fka_trial.thp (150 MB) replaces Movie/fka_opmv.thp (21 MB): the whole file is 7 times larger."""
    mod = out / "bigmovie"
    mod_ini(mod, "Big movie", "The title's opening movie is fka_trial.thp: a replacement file seven times larger than the original.")
    p = mod / "files" / "Movie" / "fka_opmv.thp"
    p.parent.mkdir(parents=True, exist_ok=True)
    d.copy_to("Movie/fka_trial.thp", p)
    print(f"  Movie/fka_opmv.thp: {d.find('Movie/fka_trial.thp')[2]} bytes (the original has {d.find('Movie/fka_opmv.thp')[2]})")


def cmd_texture(d: Disc, out: Path):
    """Texture/SYSTEM.MRG with the texels of its member 5 (the title scene's pictures) zeroed: a same-size whole-file override."""
    data = bytearray(d.read("Texture/SYSTEM.MRG"))
    start, end = 0x80CE0, 0xF3520   # member 5 (title.tpl), asset_path.c lbl_8018ADE0
    for i in range(start + 0x1000, end):   # the TPL's headers are at the start of the member; everything after is texels
        data[i] = 0
    mod = out / "texture"
    mod_ini(mod, "Damaged title texture", "Texture/SYSTEM.MRG with the texels of member 5 (title.tpl) zeroed.")
    write(mod / "files", "Texture/SYSTEM.MRG", bytes(data))


def cmd_list(d: Disc):
    for p, off, size in sorted(d.files.values()):
        print(f"{size:12d}  {p}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--disc", help="the GameCube disc image (.iso)")
    ap.add_argument("--files", help="a folder of extracted disc files instead of --disc")
    ap.add_argument("--out")
    ap.add_argument("action", choices=["modelswap", "pictureswap", "movie", "texture", "all", "list"])
    ap.add_argument("--from", dest="src", type=lambda s: int(s, 0), default=1)
    ap.add_argument("--to", dest="dst", type=lambda s: int(s, 0), default=0xB8)
    a = ap.parse_args()
    if not a.disc and not a.files:
        ap.error("--disc or --files is required")
    d = Tree(a.files) if a.files else Disc(a.disc)
    if a.action == "list":
        cmd_list(d)
        return 0
    if not a.out:
        ap.error("--out is required")
    out = Path(a.out)
    if a.action in ("modelswap", "all"):
        cmd_modelswap(d, out, a.src, a.dst)
    if a.action in ("pictureswap", "all"):
        cmd_pictureswap(d, out, a.src, a.dst)
    if a.action in ("movie", "all"):
        cmd_movie(d, out)
    if a.action in ("texture", "all"):
        cmd_texture(d, out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
