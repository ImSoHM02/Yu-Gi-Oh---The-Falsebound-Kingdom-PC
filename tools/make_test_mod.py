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
  make_test_mod.py --out <mods dir> datamod                       # stage 2: monster 0 renamed and strengthened (no disc needed)
  make_test_mod.py --out <mods dir> datamod2                      # stage 2: a second data mod that conflicts with the first
  make_test_mod.py --out <mods dir> baddata                       # stage 2: data files with every kind of mistake (all refused)
  make_test_mod.py --disc <iso> --out <mods dir> badmodel         # stage 2: broken model and texture records (refused at scan time)
  make_test_mod.py --disc <iso> --out <mods dir> eventmod         # stage 2: the story's event dialogue windows all show message 5 (events.bin)
  make_test_mod.py --out <mods dir> newmonster                    # stage 3: a new monster (Test Drake) that borrows monster 6's art (no disc needed)
  make_test_mod.py --disc <iso> --out <mods dir> newmonster --script   # ... and y01.lsc gives it at the start of Yugi's story
  make_test_mod.py --disc <iso> --out <mods dir> newmonster --own-art  # ... with its own model and picture (copies of monster 4's records)
  make_test_mod.py --out <mods dir> newmonster_first              # stage 3: a mod that loads first and defines another monster (its ids shift)
  make_test_mod.py --disc <iso> --out <mods dir> fxskin           # stage 3b: effect skins (see cmd_fxskin; --monster N picks the monster, default 54)
  make_test_mod.py --disc <iso> --out <mods dir> fxskin --texture 45 --png <file>   # ... or just write battle effect texture 45 as a PNG

Record numbers are the table indices of port/docs/mods.md (the monster id for MONSTER.MRG and PICTURE.MRG).
"""
import argparse
import os
import struct
import sys
import zlib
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
    start, end = 0x80CE0, 0xF3520   # member 5 (title.tpl), asset_path.c asset_system_offsets
    for i in range(start + 0x1000, end):   # the TPL's headers are at the start of the member; everything after is texels
        data[i] = 0
    mod = out / "texture"
    mod_ini(mod, "Damaged title texture", "Texture/SYSTEM.MRG with the texels of member 5 (title.tpl) zeroed.")
    write(mod / "files", "Texture/SYSTEM.MRG", bytes(data))


DATAMOD_MONSTERS = """# Test data mod (make_test_mod.py): monsters 0 and 1 changed by name.
[monster.0]
base_hp = 4321
base_atk = 3210
base_def = 2100
name = "Mystic Whale"
special1_name = "Tidal Crash"
trait.0.name = "Sea Lord"
card_number = 4242

[monster.1]
base_hp = 9999
growth_class = 5
aff = [10, 20, 30]
size_x = 400
name = "Tiny Titan"
"""

DATAMOD_TEXT = """# Text overrides by message id: message 5 is the PREVIEW heading in the retail bank.
[text]
5 = "PREVIEW MOD"
"""

DATAMOD2_MONSTERS = """# A second data mod: sets monster 0's base_hp too (the later mod in the load order wins) and renames monster 2.
[monster.0]
base_hp = 7777

[monster.2]
name = "Second Mod Beast"
"""

BADDATA = {
    "syntax.toml": "[monster.0]\nbase_hp = 100\nbase_hp = 200\n",
    "values.toml": ("[monster.0]\nbase_hp = 70000\ngrowth_class = 12\nhp = 5\nname = \"café\"\n"
                    "[monster.999]\nbase_hp = 1\n[widget.1]\nx = 1\n[exp]\nlevel = [1, 2, 3]\n"),
    "notes.txt": "not a data file\n",
}


def cmd_datamod(out: Path):
    mod = out / "datamod_whale"
    mod_ini(mod, "Data mod: Mystic Whale", "Monster 0 renamed Mystic Whale with new stats, monster 1 renamed Tiny Titan; the PREVIEW heading says PREVIEW MOD.")
    write(mod / "data", "monsters.toml", DATAMOD_MONSTERS.encode(), quiet=True)
    write(mod / "data", "text.toml", DATAMOD_TEXT.encode(), quiet=True)
    print(f"  {mod}")


def cmd_datamod2(out: Path):
    mod = out / "datamod_second"
    mod_ini(mod, "Data mod: second", "Sets monster 0's base_hp to 7777 and renames monster 2; conflicts with datamod_whale.")
    write(mod / "data", "monsters.toml", DATAMOD2_MONSTERS.encode(), quiet=True)
    print(f"  {mod}")


def cmd_baddata(out: Path):
    mod = out / "baddata"
    mod_ini(mod, "Bad data", "Data files with mistakes: every entry is refused with its file and line.")
    for name, text in BADDATA.items():
        write(mod / "data", name, text.encode("utf-8"), quiet=True)
    print(f"  {mod}")


EVT_TABLE = 0x8017AF80      # 52 u16 offsets (evt_offsets), the commands follow at 0x8017AFE8 (evt_commands, 0x60D0 bytes)
EVT_CODE = 0x8017AFE8
EVT_CODE_SIZE = 0x60D0
EVT_OPERANDS = [4, 2, 2, 4, 4, 3, 2, 8, 4, 9, 3, 4, 3, 2, 6, 2, 2, 0, 0, 2, 1]   # operand bytes of opcodes 0..20 (port/src/port_events.c)


def read_dol_range(d, dol_bytes, addr, size):
    """Bytes at a GameCube address of main.dol (read from the disc image, or from a main.dol file)."""
    h = dol_bytes[:0x100]
    offs = struct.unpack(">18I", h[0x00:0x48])
    addrs = struct.unpack(">18I", h[0x48:0x90])
    sizes = struct.unpack(">18I", h[0x90:0xD8])
    for o, a, s in zip(offs, addrs, sizes):
        if s and a <= addr and addr + size <= a + s:
            return dol_bytes[o + addr - a:o + addr - a + size]
    raise SystemExit(f"address 0x{addr:08X} is not in main.dol")


def cmd_eventmod(d, out: Path, dol_path=None):
    """data/events.bin: the retail event scripts with every dialogue window's message changed to message 5, and the text of message 5
    replaced, so the story's first dialogue visibly says something else."""
    if dol_path:
        dol = Path(dol_path).read_bytes()
    elif isinstance(d, Disc):
        d.f.seek(d.dol)
        dol = d.f.read(0x400000)
    else:
        dol = d.read("sys/main.dol")
    table = read_dol_range(d, dol, EVT_TABLE, 104)
    code = bytearray(read_dol_range(d, dol, EVT_CODE, EVT_CODE_SIZE))
    starts = struct.unpack(">52H", table)
    changed = 0
    seen = set()
    for s in starts:
        pc = s
        while pc not in seen:
            seen.add(pc)
            op = code[pc]
            if op == 8 and struct.unpack(">H", code[pc + 3:pc + 5])[0] != 0xFFFF:
                struct.pack_into(">H", code, pc + 3, 5)   # message 5
                changed += 1
            if op in (15, 18):
                break
            pc += 1 + EVT_OPERANDS[op]
    mod = out / "eventmod"
    mod_ini(mod, "Event mod", "Every dialogue window of the story's events shows message 5, which this mod's text file renames.")
    write(mod / "data", "events.bin", table + bytes(code), quiet=True)
    write(mod / "data", "text.toml", b'[text]\n5 = "EVENT MOD: THE STORY DIALOGUE IS REPLACED"\n', quiet=True)
    print(f"  {mod}: {changed} talk commands changed")


def cmd_badmodel(d: Disc, out: Path):
    """Damaged copies of real records: the scan refuses each of them with a message instead of the game failing when it loads one."""
    mod = out / "badmodel"
    mod_ini(mod, "Bad model records", "Damaged model and texture records (cut off, corrupt header, wrong magic, width 0): all refused when the mods are scanned.")
    rec = d.read("Model/MONSTER.MRG", 4 << 19, 0x80000)
    size = struct.unpack(">I", rec[:4])[0]
    write(mod / "files", "Model/MONSTER.MRG/050.dat", rec[:0x2000])                      # cut off: the tables at the end are missing
    bad = bytearray(rec[:size])
    struct.pack_into(">I", bad, 8, 0x20000)                                              # a relocation count the archive cannot hold
    write(mod / "files", "Model/MONSTER.MRG/051.dat", bytes(bad))
    bad = bytearray(rec[:size])
    bad[0x20:0x40] = bytes(range(32))                                                    # garbage where the scene's first words are
    for i in range(size - 0x400, size):                                                  # and in the symbol table at the end
        bad[i] = (i * 37) & 0xFF
    write(mod / "files", "Model/MONSTER.MRG/052.dat", bytes(bad))
    pic = bytearray(d.read("Texture/PICTURE.MRG", 3 * 0x1240, 0x1240))
    tbl = struct.unpack(">I", pic[8:12])[0]
    img = struct.unpack(">I", pic[tbl:tbl + 4])[0]
    ok = bytes(pic)
    pic[0:4] = b"\x12\x34\x56\x78"
    write(mod / "files", "Texture/PICTURE.MRG/050.tpl", bytes(pic))                    # wrong magic
    pic = bytearray(ok)
    struct.pack_into(">H", pic, img + 2, 0)                                              # width 0
    write(mod / "files", "Texture/PICTURE.MRG/051.tpl", bytes(pic))
    pic = bytearray(ok)
    struct.pack_into(">I", pic, img + 8, 0x1200)                                         # texels at 0x1200: the picture's 0x1240-byte record cannot hold them
    write(mod / "files", "Texture/PICTURE.MRG/052.tpl", bytes(pic))
    write(mod / "files", "Texture/PICTURE.MRG/053.tpl", ok)                              # one good one: monster 3's picture as monster 53's (accepted)


NEWMON_TOML = """# A new monster (mods stage 3, port/docs/mods.md): it starts as a copy of Red-Eyes B. Dragon (monster 6) and borrows its model,
# picture, sounds and attack effect; the entries below change its stats and texts.
[new_monster.newmontest_drake]
donor = 6
base_hp = 4321
base_atk = 3210
base_def = 2109
book_order = 200
name = "Test Drake"
trait.0.name = "Drake Scale"
special1_name = "Drake Blast"
"""

NEWMON_ART_TOML = """model = "monsters/drake/model.dat"
picture = "monsters/drake/picture.tpl"
"""

NEWMON_FIRST_TOML = """# Loads before NewMonTest (alphabetical order) and defines one more new monster, so the Test Drake gets the next id.
[new_monster.aaa_other]
donor = 1
name = "Other Test Monster"
"""


def cmd_newmonster(d, out: Path, script=False, own_art=False):
    mod = out / "NewMonTest"
    text = NEWMON_TOML + (NEWMON_ART_TOML if own_art else "")
    mod_ini(mod, "New monster test", "Adds Test Drake (id 187 when it is the only new monster), a copy of Red-Eyes B. Dragon with other stats and texts.")
    write(mod / "data", "monsters.toml", text.encode(), quiet=True)
    if own_art:
        rec = d.read("Model/MONSTER.MRG", 4 << 19, 0x80000)
        size = struct.unpack(">I", rec[:4])[0]
        write(mod / "monsters" / "drake", "model.dat", rec[:size], quiet=True)                 # monster 4's model as the drake's own
        write(mod / "monsters" / "drake", "picture.tpl", d.read("Texture/PICTURE.MRG", 4 * 0x1240, 0x1240), quiet=True)
    if script:
        lsc = bytearray(d.read("y01.lsc"))
        cmd = 0x130 + 0x60                                                                   # the story start's first "remove monster 0x36"
        assert struct.unpack(">HBB", lsc[cmd:cmd + 4]) == (36, 1, 0x36), "y01.lsc is not the retail script"
        lsc[cmd:cmd + 16] = struct.pack(">HHBBB", 35, 0xBB, 0, 1, 0) + bytes(9)            # give monster 187 at level 1, no popup
        write(mod / "files", "y01.lsc", bytes(lsc), quiet=True)
    print(f"  {mod}{' (y01.lsc gives monster 187)' if script else ''}{' (own model and picture)' if own_art else ''}")


def cmd_capmod(d, out: Path, count: int, own_every: int):
    """A mod with `count` new monsters (port/docs/monster-limit.md section 12: 9,809 fills every usable id). Donors cycle over the roster;
    fixed ids 9999 (own model and picture: monster 4's), 4096 (own model: monster 6's) and 9000 (borrowed art); with own_every > 0 every
    own_every-th automatic monster also gets an own model and picture (copies of monster (i % 177)'s records, shared files)."""
    mod = out / "CapMonsters"
    mod_ini(mod, f"Cap monsters ({count})", f"{count} new monsters for the 16-bit id limit test.")
    files = {}

    def art(src, picture=True):
        if src not in files:
            rec = d.read("Model/MONSTER.MRG", src << 19, 0x80000)
            size = struct.unpack(">I", rec[:4])[0]
            write(mod / "art", f"m{src:03d}.dat", rec[:size], quiet=True)
            write(mod / "art", f"p{src:03d}.tpl", d.read("Texture/PICTURE.MRG", src * 0x1240, 0x1240), quiet=True)
            files[src] = 1
        return f'model = "art/m{src:03d}.dat"\n' + (f'picture = "art/p{src:03d}.tpl"\n' if picture else "")

    fixed = {0: (9999, art(4)), 1: (4096, art(6, picture=False)), 2: (9000, "")}
    lines = []
    for i in range(count):
        lines.append(f"[new_monster.cap_{i:05d}]\ndonor = {i % 0xB1}\nbase_hp = {1000 + i % 8000}\nbase_atk = {900 + i % 7000}\n"
                     f"book_order = {i % 10000}\nname = \"Cap {i:05d}\"\n")
        if i in fixed:
            lines.append(f"id = {fixed[i][0]}\n{fixed[i][1]}")
        elif own_every and i % own_every == 0:
            lines.append(art(i % 0xB1))
        lines.append("\n")
    write(mod / "data", "monsters.toml", "".join(lines).encode(), quiet=True)
    print(f"  {mod} ({count} new monsters, {len(files)} own model and picture files)")


def cmd_newmonster_first(out: Path):
    mod = out / "AAA_NewMonFirst"
    mod_ini(mod, "New monster loaded first", "Defines one more new monster and loads before NewMonTest, so the Test Drake's id moves up by one.")
    write(mod / "data", "monsters.toml", NEWMON_FIRST_TOML.encode(), quiet=True)
    print(f"  {mod}")


# ---- effect skins (stage 3b) -------------------------------------------------------------------------------------------------------

def _rgb565(c):
    return ((c >> 11) & 31) * 255 // 31, ((c >> 5) & 63) * 255 // 63, (c & 31) * 255 // 31


def decode_tpl_image(tpl: bytes, index: int):
    """One image of a TPL as (width, height, RGBA bytes). Handles the formats of the battle effect set: CMPR (14), IA8 (3), IA4 (2)."""
    count, table = struct.unpack(">II", tpl[4:12])
    assert 0 <= index < count, f"the TPL has {count} images"
    img_off, _ = struct.unpack(">II", tpl[table + 8 * index:table + 8 * index + 8])
    h, w, fmt, data = struct.unpack(">HHII", tpl[img_off:img_off + 12])
    px = bytearray(w * h * 4)

    def put(x, y, r, g, b, a):
        if x < w and y < h:
            o = (y * w + x) * 4
            px[o:o + 4] = bytes((r, g, b, a))

    if fmt == 14:   # CMPR: 8x8 tiles of four 4x4 DXT1 blocks, big-endian colours, 2-bit indices high bits first
        pos = data
        for ty in range(0, h, 8):
            for tx in range(0, w, 8):
                for sb in range(4):
                    c0, c1, bits = struct.unpack(">HHI", tpl[pos:pos + 8])
                    pos += 8
                    a0, a1 = _rgb565(c0), _rgb565(c1)
                    if c0 > c1:
                        pal = [a0 + (255,), a1 + (255,), tuple((2 * x + y) // 3 for x, y in zip(a0, a1)) + (255,),
                               tuple((x + 2 * y) // 3 for x, y in zip(a0, a1)) + (255,)]
                    else:
                        pal = [a0 + (255,), a1 + (255,), tuple((x + y) // 2 for x, y in zip(a0, a1)) + (255,), (0, 0, 0, 0)]
                    bx, by = tx + (sb & 1) * 4, ty + (sb >> 1) * 4
                    for i in range(16):
                        put(bx + i % 4, by + i // 4, *pal[(bits >> (30 - 2 * i)) & 3])
    elif fmt == 3:  # IA8: 4x4 tiles of (alpha, intensity) byte pairs
        pos = data
        for ty in range(0, h, 4):
            for tx in range(0, w, 4):
                for i in range(16):
                    a, v = tpl[pos], tpl[pos + 1]
                    pos += 2
                    put(tx + i % 4, ty + i // 4, v, v, v, a)
    elif fmt == 2:  # IA4: 8x4 tiles of one byte each, alpha in the high nibble
        pos = data
        for ty in range(0, h, 4):
            for tx in range(0, w, 8):
                for i in range(32):
                    b = tpl[pos]
                    pos += 1
                    v, a = (b & 15) * 17, (b >> 4) * 17
                    put(tx + i % 8, ty + i // 8, v, v, v, a)
    else:
        raise SystemExit(f"texture format {fmt} is not handled here")
    return w, h, bytes(px)


def png_bytes(w, h, rgba: bytes) -> bytes:
    raw = b"".join(b"\0" + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)

    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def effect_texture(d, index):
    return decode_tpl_image(d.read("Texture/EFFECT.MRG"), index)


def recolour_green_stripes(w, h, rgba):
    """The test picture: the texture's brightness as green, with dark diagonal stripes, so the replacement is unmistakable."""
    out = bytearray(rgba)
    for y in range(h):
        for x in range(w):
            o = (y * w + x) * 4
            r, g, b, a = rgba[o:o + 4]
            v = max(r, g, b)
            if ((x + y) // 6) % 2:
                v = v // 3
            out[o:o + 4] = bytes((v // 5, v, v // 3, a))
    return bytes(out)


FXSKIN_TOML = """# Effect skins (mods stage 3b, port/docs/mods.md "Mods, stage 3b: effect skins"): monster {mon} attacks with Blue-Eyes White Dragon's
# funnel (module b172) in a green skin: texture 45 of the battle effect set is replaced and every colour is tinted.
[effect_skin.fxskintest_green]
texture.45 = "skins/green/beam45.png"
tint = [90, 255, 140]
hue = 0

[monster.{mon}]
basic_effect = 172
effect_skin = "fxskintest_green"
"""

FXSKIN_MODULE_ONLY_TOML = """# Monster {mon} attacks with Blue-Eyes White Dragon's funnel (module b172), with no skin (the reference for FxSkinTest).
[monster.{mon}]
basic_effect = 172
"""

FXSKIN_NOOP_TOML = """# A skin and a module choice for monsters that are not in the battle demo of PORT_SEED=5: nothing it draws may change.
[effect_skin.fxskinnoop_red]
texture.45 = "skins/red/beam45.png"
tint = [255, 60, 60]
[monster.150]
effect_skin = "fxskinnoop_red"
basic_effect = 3
"""

FXSKIN_NEWMON_TOML = """# The stage 3 test monster (a copy of Red-Eyes B. Dragon) attacking with Blue-Eyes White Dragon's funnel in the green skin. Install with
# NewMonTest (make_test_mod.py newmonster); the entries name its key.
[new_monster.newmontest_drake]
basic_effect = 172
effect_skin = "fxskinnewmon_green"

[effect_skin.fxskinnewmon_green]
texture.45 = "skins/green/beam45.png"
tint = [90, 255, 140]
"""


def cmd_fxskin(d, out: Path, mon: int, texture=None, png=None):
    if texture is not None:
        w, h, rgba = effect_texture(d, texture)
        Path(png).write_bytes(png_bytes(w, h, rgba))
        print(f"  {png}: battle effect texture {texture}, {w}x{h}")
        return
    w, h, rgba = effect_texture(d, 45)
    green = png_bytes(w, h, recolour_green_stripes(w, h, rgba))
    mod = out / "FxSkinTest"
    mod_ini(mod, "Effect skin test", f"Monster {mon} attacks with module b172 in a green skin (texture 45 replaced, colours tinted).")
    write(mod / "data", "skins.toml", FXSKIN_TOML.format(mon=mon).encode(), quiet=True)
    write(mod, "skins/green/beam45.png", green, quiet=True)
    mod = out / "FxModuleOnly"
    mod_ini(mod, "Effect module only", f"Monster {mon} attacks with module b172, no skin.")
    write(mod / "data", "module.toml", FXSKIN_MODULE_ONLY_TOML.format(mon=mon).encode(), quiet=True)
    mod = out / "FxSkinNoop"
    mod_ini(mod, "Effect skin, unused", "A skin and a module choice for a monster that is not in the test battle.")
    write(mod / "data", "skins.toml", FXSKIN_NOOP_TOML.encode(), quiet=True)
    red = bytearray(rgba)
    for i in range(0, len(red), 4):
        red[i + 1] = red[i + 2] = 0
    write(mod, "skins/red/beam45.png", png_bytes(w, h, bytes(red)), quiet=True)
    mod = out / "FxSkinNewMon"
    mod_ini(mod, "Effect skin for the test drake", "The stage 3 test monster attacks with module b172 in a green skin (needs NewMonTest).")
    write(mod / "data", "skins.toml", FXSKIN_NEWMON_TOML.encode(), quiet=True)
    write(mod, "skins/green/beam45.png", green, quiet=True)
    print(f"  {out / 'FxSkinTest'}, {out / 'FxModuleOnly'}, {out / 'FxSkinNoop'}, {out / 'FxSkinNewMon'} (monster {mon})")


def cmd_list(d: Disc):
    for p, off, size in sorted(d.files.values()):
        print(f"{size:12d}  {p}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--disc", help="the GameCube disc image (.iso)")
    ap.add_argument("--files", help="a folder of extracted disc files instead of --disc")
    ap.add_argument("--out")
    ap.add_argument("action", choices=["modelswap", "pictureswap", "movie", "texture", "all", "list", "datamod", "datamod2", "baddata", "badmodel", "eventmod",
                                       "newmonster", "newmonster_first", "fxskin", "capmod"])
    ap.add_argument("--count", type=int, default=9809, help="capmod: how many new monsters (9,809 fills every usable id)")
    ap.add_argument("--own-every", type=int, default=500, help="capmod: every N-th monster gets its own model and picture (0: only the fixed ones)")
    ap.add_argument("--script", action="store_true", help="newmonster: y01.lsc gives the new monster at the start of Yugi's story (needs --disc)")
    ap.add_argument("--own-art", action="store_true", help="newmonster: its own model and picture (copies of monster 4's; needs --disc)")
    ap.add_argument("--monster", type=lambda s: int(s, 0), default=54, help="fxskin: the monster that gets the module and the skin (54, Celtic Guardian, attacks at game frame 1980 in the "
                    "battle demo of PORT_SEED=5 with --movie-file none)")
    ap.add_argument("--texture", type=int, help="fxskin: only write battle effect texture N as a PNG (to --png)")
    ap.add_argument("--png", help="fxskin --texture: the PNG file to write")
    ap.add_argument("--from", dest="src", type=lambda s: int(s, 0), default=1)
    ap.add_argument("--to", dest="dst", type=lambda s: int(s, 0), default=0xB8)
    a = ap.parse_args()
    if a.action == "newmonster_first" or (a.action == "newmonster" and not a.script and not a.own_art):
        if not a.out:
            ap.error("--out is required")
        if a.action == "newmonster":
            cmd_newmonster(None, Path(a.out))
        else:
            cmd_newmonster_first(Path(a.out))
        return 0
    if a.action in ("datamod", "datamod2", "baddata"):   # data mods need no disc
        if not a.out:
            ap.error("--out is required")
        {"datamod": cmd_datamod, "datamod2": cmd_datamod2, "baddata": cmd_baddata}[a.action](Path(a.out))
        return 0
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
    if a.action == "badmodel":
        cmd_badmodel(d, out)
    if a.action == "eventmod":
        cmd_eventmod(d, out)
    if a.action == "newmonster":
        cmd_newmonster(d, out, a.script, a.own_art)
    if a.action == "fxskin":
        cmd_fxskin(d, out, a.monster, a.texture, a.png)
    if a.action == "capmod":
        cmd_capmod(d, out, a.count, a.own_every)
    return 0


if __name__ == "__main__":
    sys.exit(main())
