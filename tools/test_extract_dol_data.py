#!/usr/bin/env python3
"""Tests for extract_dol_data.py on a synthetic DOL (no game data is read or needed).

  python port/tools/test_extract_dol_data.py
"""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import extract_dol_data as x  # noqa: E402


def make_dol(sections):
    """sections: list of (load address, payload bytes) -> a DOL image with those data sections."""
    offsets = [0] * 18
    addrs = [0] * 18
    sizes = [0] * 18
    body = b""
    off = 0x100
    for i, (addr, payload) in enumerate(sections):
        offsets[7 + i] = off + len(body)
        addrs[7 + i] = addr
        sizes[7 + i] = len(payload)
        body += payload
    header = struct.pack(">18I", *offsets) + struct.pack(">18I", *addrs) + struct.pack(">18I", *sizes)
    return header.ljust(0x100, b"\0") + body


class ExtractTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        (self.dir / "src/game").mkdir(parents=True)
        (self.dir / "config/GYFEA4").mkdir(parents=True)
        # u32 table: 1, 0x01020304, 0xFFFFFFFF; u16 table: 0x0102, 0xFFFE; byte table: 1 2 3 4
        payload = (struct.pack(">3I", 1, 0x01020304, 0xFFFFFFFF) + struct.pack(">2H", 0x0102, 0xFFFE)
                   + bytes([1, 2, 3, 4]))
        (self.dir / "main.dol").write_bytes(make_dol([(0x80100000, payload)]))
        (self.dir / "config/GYFEA4/symbols.txt").write_text(
            "lbl_80100000 = .rodata:0x80100000; // type:object size:0xC data:4byte\n"
            "lbl_8010000C = .rodata:0x8010000C; // type:object size:0x4\n"
            "lbl_80100010 = .rodata:0x80100010; // type:object size:0x4\n"
            "lbl_80300000 = .bss:0x80300000; // type:object size:0x4\n", encoding="utf-8")
        (self.dir / "src/game/a.c").write_text(
            "extern u32 lbl_80100000[];\nextern u16 lbl_8010000C[];\nextern u8 lbl_80100010[];\n"
            "extern u8 lbl_80300000[];\n", encoding="utf-8")

    def tearDown(self):
        self.tmp.cleanup()

    def table(self, body):
        p = self.dir / "t.toml"
        p.write_text(body, encoding="utf-8")
        return p

    def run_extract(self, table_body, verify=False):
        out = self.dir / "out/gen.c"
        rc = x.extract(self.dir / "main.dol", self.dir, self.dir / "config/GYFEA4/symbols.txt",
                       self.table(table_body), out, verify_sha1=verify)
        self.assertEqual(rc, 0)
        return out.read_text(encoding="utf-8")

    def test_typed_swap(self):
        text = self.run_extract(
            '[[symbol]]\nname="lbl_80100000"\ntype="u32"\ndeclared_in=["src/game/a.c"]\n'
            '[[symbol]]\nname="lbl_8010000C"\ntype="u16"\ndeclared_in=["src/game/a.c"]\n'
            '[[symbol]]\nname="lbl_80100010"\ntype="u8"\ndeclared_in=["src/game/a.c"]\n')
        self.assertIn("u32 lbl_80100000[3] = {\n    0x1, 0x1020304, 0xFFFFFFFF,\n};", text)
        self.assertIn("u16 lbl_8010000C[2] = {\n    0x102, 0xFFFE,\n};", text)
        self.assertIn("u8 lbl_80100010[4] = {\n    0x1, 0x2, 0x3, 0x4,\n};", text)

    def test_size_override_extracts_a_longer_run(self):
        # lbl_8010000C is listed with 4 bytes; the table says it heads a run of 8 (itself and lbl_80100010)
        text = self.run_extract(
            '[[symbol]]\nname="lbl_8010000C"\ntype="u16"\nsize=8\ndeclared_in=["src/game/a.c"]\n')
        self.assertIn("u16 lbl_8010000C[4] = {\n    0x102, 0xFFFE, 0x102, 0x304,\n};", text)

    def test_signed_types(self):
        (self.dir / "src/game/b.c").write_text("extern s16 lbl_8010000C[];\n", encoding="utf-8")
        text = self.run_extract('[[symbol]]\nname="lbl_8010000C"\ntype="s16"\ndeclared_in=["src/game/b.c"]\n')
        self.assertIn("s16 lbl_8010000C[2] = {\n    258, -2,\n};", text)

    def test_wrong_declared_type_is_rejected(self):
        with self.assertRaises(x.ExtractError) as cm:
            self.run_extract('[[symbol]]\nname="lbl_80100000"\ntype="u16"\ndeclared_in=["src/game/a.c"]\n')
        self.assertIn("decomp declares u32", str(cm.exception))

    def test_missing_declaration_is_rejected(self):
        with self.assertRaises(x.ExtractError):
            self.run_extract('[[symbol]]\nname="lbl_80100000"\ntype="u32"\ndeclared_in=[]\n')

    def test_bss_symbol_is_rejected(self):
        with self.assertRaises(x.ExtractError) as cm:
            self.run_extract('[[symbol]]\nname="lbl_80300000"\ntype="u8"\ndeclared_in=["src/game/a.c"]\n')
        self.assertIn("not inside one initialised section", str(cm.exception))

    def test_wrong_sha1_is_rejected(self):
        with self.assertRaises(x.ExtractError) as cm:
            self.run_extract('[[symbol]]\nname="lbl_80100000"\ntype="u32"\ndeclared_in=["src/game/a.c"]\n',
                             verify=True)
        self.assertIn("expected " + x.EXPECTED_SHA1, str(cm.exception))

    def test_missing_dol_is_reported(self):
        with self.assertRaises(x.ExtractError) as cm:
            x.extract(self.dir / "nope.dol", self.dir, self.dir / "config/GYFEA4/symbols.txt",
                      self.table(""), self.dir / "o.c")
        self.assertIn("main.dol not found", str(cm.exception))


if __name__ == "__main__":
    unittest.main()
