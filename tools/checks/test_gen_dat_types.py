#!/usr/bin/env python3
"""Tests of tools/gen_dat_types.py.

    python tools/checks/test_gen_dat_types.py

The type-string parser tests need nothing. The pipeline tests run clang (Visual Studio's, as
vcenv.py finds it) over tools/checks/test_data/dat_sample.h and a few deliberately wrong headers;
they are skipped when clang cannot be found.
"""
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))  # gen_dat_types.py lives in tools/
import gen_dat_types as g  # noqa: E402


def have_clang() -> bool:
    try:
        g.find_clang(None)
        return True
    except g.GenError:
        return False


class TypeParser(unittest.TestCase):
    def t(self, s):
        return g.parse_type(s)

    def test_scalars(self):
        self.assertEqual((self.t("unsigned short").k, self.t("unsigned short").size), ("int", 2))
        self.assertEqual(self.t("float").k, "float")
        self.assertEqual(self.t("long long").size, 8)
        self.assertEqual(self.t("char").cname, "char")
        self.assertEqual(self.t("unsigned char").cname, "unsigned char")

    def test_pointers_and_arrays(self):
        p = self.t("HSD_Joint *")
        self.assertEqual((p.k, p.to.k, p.to.name), ("ptr", "name", "HSD_Joint"))
        a = self.t("f32 (*)[5]")          # pointer to array of 5
        self.assertEqual((a.k, a.to.k, a.to.n), ("ptr", "arr", 5))
        m = self.t("f32[3][4]")          # array of 3 arrays of 4
        self.assertEqual((m.k, m.n, m.to.k, m.to.n), ("arr", 3, "arr", 4))
        pp = self.t("struct HSD_ImageDesc **")
        self.assertEqual((pp.k, pp.to.k, pp.to.to.k, pp.to.to.tagname), ("ptr", "ptr", "tag", "HSD_ImageDesc"))

    def test_functions(self):
        f = self.t("void (*)(HSD_JObj *, f32 **, s32)")
        self.assertEqual((f.k, f.to.k), ("ptr", "func"))
        self.assertEqual(self.t("f32 (*)(void *)").to.k, "func")

    def test_anonymous(self):
        a = self.t("struct (unnamed struct at F:\\x\\y.h:12:5)")
        self.assertEqual((a.k, a.tagkind), ("anon", "struct"))

    def test_qualifiers(self):
        self.assertEqual(self.t("const char *").to.cname, "char")
        self.assertEqual(self.t("u8 *const").k, "ptr")


class Annotations(unittest.TestCase):
    def test_parse(self):
        A = g.parse_anns(["count(n_display << 5)", "if((flags & 0x3000) == POBJ_SKIN)", "blob", "terminated_at(joint, 0)"], "x")
        self.assertEqual(A["count"], "n_display << 5")
        self.assertEqual(A["if"], "(flags & 0x3000) == POBJ_SKIN")
        self.assertTrue(A["blob"])
        self.assertEqual(A["terminated_at"], ("joint", "0"))

    def test_unsupported(self):
        with self.assertRaises(g.GenError):
            g.parse_anns(["bind(a, b)"], "x")


@unittest.skipUnless(have_clang(), "clang not found")
class Pipeline(unittest.TestCase):
    def run_gen(self, header_text=None, roots=("SRoot",), extra_decl=""):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        tdir = Path(tmp.name)
        data = HERE / "test_data"
        if header_text is not None:
            (tdir / "dat_sample.h").write_text(header_text, encoding="utf-8")
            data = tdir
        cfg = tdir / "t.toml"
        cfg.write_text('headers = ["dat_sample.h"]\nroots = [%s]\n[functions]\n' % ", ".join(f'"{r}"' for r in roots), encoding="utf-8")
        gen, listing = g.generate(cfg, tdir / "out", "", None, [str(data)])
        return gen, listing, tdir / "out"

    def test_sample(self):
        gen, listing, out = self.run_gen()
        # scalar runs are coalesced when both layouts are contiguous (across member boundaries too); nested structs are flattened
        self.assertIn("count: U32 x1", listing)
        self.assertIn("mode..tint.a: U8 x5", listing)
        self.assertIn("pos.x..m: F32 x9", listing)
        # pointer classification
        self.assertIn("leaves: obj_array -> SLeaf count[s->count]", listing)
        self.assertIn("one: obj -> SLeaf", listing)
        self.assertIn("lists: ptr_array_of_arrays -> SLeaf count[s->n]", listing)
        self.assertIn("raw: blob count[s->count * 4]", listing)
        self.assertIn("palette: blob count[s->n] x2 bytes", listing)      # u16 elements: bytes = count * 2
        self.assertIn("vertices: blob extent", listing)
        self.assertIn("unknown: untyped", listing)
        self.assertIn("key: id", listing)
        self.assertIn("label: string", listing)
        self.assertIn("next: obj -> SRoot", listing)
        self.assertIn("items: obj_array -> SItem", listing)
        self.assertIn("nulled: ptr_array -> SLeaf", listing)
        self.assertIn("rows: obj_array -> floatx4 count[3]", listing)
        # terminators recorded per element type
        self.assertIn("SItem (struct SItem): file size 0x8, terminated by ('id', '0')", listing)
        self.assertIn("SLeaf (struct SLeaf): file size 0x8, terminated by (None, '0')", listing)   # from the SLeafList typedef
        # unions: the common prefix is unconditional, the variants are conditional and first-match
        self.assertIn("common.name: string", listing)
        # b.x lies where a.x does and means the same: one field, valid under either condition (b's after a's first-match negation)
        self.assertIn("a.x: F32 x1   if ((s->common.kind == 1 || s->common.kind == 2)) || ((s->common.kind == 3) && !(s->common.kind == 1 || s->common.kind == 2))", listing)
        self.assertIn("a.y: F32 x1   if (s->common.kind == 1 || s->common.kind == 2)", listing)
        self.assertIn("v.p: obj -> SLeaf   if (s->mode == 1)", listing)
        self.assertIn("v.f: F32 x1   if (s->mode == 2) && !(s->mode == 1)", listing)
        self.assertNotIn("v.i", listing)    # DAT_IF(false): a layout-only alias
        # the nested array type is its own descriptor
        self.assertIn("floatx4: scalar array of 4 x float", listing)

    def test_generated_c_compiles(self):
        gen, listing, out = self.run_gen()
        env = g.build_env()
        for target in ("x86_64-pc-windows-msvc", "i686-pc-windows-msvc"):
            cmd = [g.find_clang(None), f"--target={target}", "-x", "c", "-std=gnu11", "-fms-extensions", "-fms-compatibility", "-fsyntax-only", "-Wno-everything",
                   "-include", str(g.PORT_ROOT / "include/port_prelude.h"),
                   "-I", str(g.PORT_ROOT / "src"), "-I", str(g.REPO / "include"), "-I", str(HERE / "test_data"), "-I", str(out), str(out / "dat_types_gen.c")]
            r = subprocess.run(cmd, capture_output=True, env=env)
            self.assertEqual(r.returncode, 0, r.stderr.decode("utf-8", "replace")[:2000])

    def test_bitfield_is_refused(self):
        with self.assertRaisesRegex(g.GenError, "bit-field"):
            self.run_gen("""#include <dat_macros.h>
typedef unsigned char u8;
typedef struct SRoot { u8 a : 3; u8 b : 5; } SRoot;
""")

    def test_union_member_after_an_always_valid_one(self):
        with self.assertRaisesRegex(g.GenError, "no DAT_IF"):
            self.run_gen("""#include <dat_macros.h>
typedef struct SRoot { union { int a; float b; } u; } SRoot;
""")

    def test_incomplete_pointee_is_refused(self):
        with self.assertRaisesRegex(g.GenError, "incomplete"):
            self.run_gen("""#include <dat_macros.h>
struct Opaque;
typedef struct SRoot { struct Opaque* p; } SRoot;
""")

    def test_conflicting_terminators(self):
        with self.assertRaisesRegex(g.GenError, "terminated two ways"):
            self.run_gen("""#include <dat_macros.h>
typedef struct SItem { unsigned a; unsigned b; } SItem;
typedef struct SRoot { SItem* x DAT_TERMINATED(0); SItem* y DAT_TERMINATED_AT(b, 0); } SRoot;
""")

    def test_unknown_annotation(self):
        with self.assertRaisesRegex(g.GenError, "not supported"):
            self.run_gen("""#include <dat_macros.h>
typedef struct SRoot { int* p DAT_SCRIPT(x, 1); } SRoot;
""")


if __name__ == "__main__":
    unittest.main()
