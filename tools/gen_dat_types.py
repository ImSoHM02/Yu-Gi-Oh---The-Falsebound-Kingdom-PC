#!/usr/bin/env python3
"""Generate the type descriptors of src/dat_convert from the decomp headers.

An HSD archive (and the game's own archives, TPL files) is a big-endian image of
32-bit-pointer structs. The PC port rebuilds the structs in host layout at load
time (src/dat_convert.c); for that it needs, per struct, the GameCube layout,
the host layout, which fields are scalars, pointers (and what they point to), how
long the arrays are and which union member is live. All of that is in the decomp
headers: the C declarations plus the DAT_* annotations (include/dat_macros.h) that
cover what a declaration cannot say. This tool reads them with clang:

  * the annotations and the declarations come from clang's text AST dump of a
    translation unit that includes the archive headers, compiled with
    -DDAT_ANNOTATIONS (the macros then expand to btf_decl_tag attributes whose
    text the dump prints);
  * the GameCube layout comes from an i686 compile (clang's i686-pc-windows-msvc
    layout, or i686-pc-linux-gnu -malign-double on Linux, see target_args,
    equals the PowerPC EABI layout for these types, which the spike's
    selfcheck showed), the host layout is left to the C compiler: the generated C
    uses offsetof()/sizeof() for it. Both come from a probe translation unit whose
    enumerators are __builtin_offsetof/sizeof expressions, which the text dump
    prints with their evaluated value.

Output: one C file with the DatType/DatField tables, one header declaring them,
and optionally a human readable listing. See docs/dat-generator.md.

Usage (from a plain shell; the MSVC environment is captured with vcenv.py when
INCLUDE is not set):

    python tools/gen_dat_types.py --aurora <aurora checkout> --out-dir <dir>
"""
from __future__ import annotations

import argparse
import itertools
import os
import re
import subprocess
import sys
import tomllib
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from port_paths import DECOMP_ROOT, PORT_ROOT  # noqa: E402
REPO = DECOMP_ROOT


class GenError(Exception):
    pass


# ---------------------------------------------------------------------------
# clang text AST
# ---------------------------------------------------------------------------

_LINE = re.compile(r"^([ |`\-]*)([A-Za-z_]\w*) (0x[0-9a-fA-F]+)(.*)$")
_VALUE = re.compile(r"^([ |`\-]*)value: (\w+) (-?\w+)\s*$")
_ATTR_STR = re.compile(r'"((?:[^"\\]|\\.)*)"\s*$')


class Node:
    __slots__ = ("kind", "rest", "kids")

    def __init__(self, kind: str, rest: str):
        self.kind = kind
        self.rest = rest
        self.kids: list[Node] = []


def parse_ast(text: str) -> Node:
    root: Node | None = None
    stack: list[Node] = []
    for line in text.splitlines():
        m = _LINE.match(line)
        if m:
            depth = len(m.group(1)) // 2
            node = Node(m.group(2), m.group(4))
        else:
            m = _VALUE.match(line)
            if not m:
                continue
            depth = len(m.group(1)) // 2
            node = Node("value", m.group(2) + " " + m.group(3))
        del stack[depth:]
        if stack:
            stack[-1].kids.append(node)
        elif root is None:
            root = node
        stack.append(node)
    if root is None:
        raise GenError("clang printed no AST")
    return root


def attr_string(n: Node) -> str | None:
    m = _ATTR_STR.search(n.rest)
    if not m:
        return None
    return m.group(1).replace('\\"', '"').replace("\\\\", "\\")


# ---------------------------------------------------------------------------
# C type strings as clang prints them
# ---------------------------------------------------------------------------

BUILTIN_WORDS = {"void", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "_Bool", "bool", "__int64"}
QUALS = {"const", "volatile", "restrict", "__restrict"}
_TOK = re.compile(r"\s*(?:(\((?:unnamed|anonymous)[^)]*\))|([A-Za-z_]\w*)|(\d+)|(\.\.\.)|([*()\[\],]))")


class Ty:
    """k: void int float ptr arr func tag anon name rec
    int: size signed cname | float: size | ptr/arr/func: to (n for arr) | tag: tagkind tagname | anon: text (tagkind)
    name: a typedef name | rec: the Rec (only after resolution)"""

    def __init__(self, k: str, **kw):
        self.k = k
        self.__dict__.update(kw)

    def __repr__(self) -> str:
        return f"Ty({self.k}, {', '.join(f'{k}={v}' for k, v in self.__dict__.items() if k != 'k')})"


def _builtin(words: list[str]) -> Ty:
    ws = [w for w in words if w not in ("signed",)]
    uns = "unsigned" in ws
    ws = [w for w in ws if w != "unsigned"]
    if ws == ["void"]:
        return Ty("void")
    if ws in (["float"],):
        return Ty("float", size=4)
    if ws in (["double"], ["long", "double"]):
        return Ty("float", size=8)
    if ws in (["_Bool"], ["bool"]):
        return Ty("int", size=1, signed=False, cname="unsigned char")
    if ws == ["char"]:
        return Ty("int", size=1, signed=not uns and "unsigned" not in words, cname="char" if not uns and "signed" not in words else ("unsigned char" if uns else "signed char"))
    if ws == ["short"] or ws == ["short", "int"]:
        return Ty("int", size=2, signed=not uns, cname="unsigned short" if uns else "short")
    if ws in (["int"], []):
        return Ty("int", size=4, signed=not uns, cname="unsigned int" if uns else "int")
    if ws in (["long"], ["long", "int"]):
        return Ty("int", size=4, signed=not uns, cname="unsigned long" if uns else "long")
    if ws in (["long", "long"], ["long", "long", "int"], ["__int64"]):
        return Ty("int", size=8, signed=not uns, cname="unsigned long long" if uns else "long long")
    raise GenError(f"unsupported builtin type: {' '.join(words)}")


class TypeParser:
    def __init__(self, s: str):
        self.s = s
        self.toks: list[str] = []
        pos = 0
        s2 = s.strip()
        while pos < len(s2):
            m = _TOK.match(s2, pos)
            if not m or m.end() == pos:
                raise GenError(f"cannot tokenize type '{s}' at {s2[pos:pos + 20]!r}")
            self.toks.append(m.group(0).strip())
            pos = m.end()
        self.i = 0

    def peek(self, k: int = 0) -> str | None:
        return self.toks[self.i + k] if self.i + k < len(self.toks) else None

    def next(self) -> str:
        t = self.peek()
        if t is None:
            raise GenError(f"unexpected end of type '{self.s}'")
        self.i += 1
        return t

    def parse(self) -> Ty:
        base = self.specifiers()
        return self.abs_declarator()(base)

    def skip_quals(self) -> None:
        while self.peek() in QUALS:
            self.i += 1

    def specifiers(self) -> Ty:
        self.skip_quals()
        t = self.next()
        if t in ("struct", "union", "enum"):
            n = self.next()
            if n.startswith("("):
                ty = Ty("anon", text=n, tagkind=t)
            else:
                ty = Ty("tag", tagkind=t, tagname=n)
        elif t in BUILTIN_WORDS:
            words = [t]
            while self.peek() in BUILTIN_WORDS:
                words.append(self.next())
            ty = _builtin(words)
        else:
            ty = Ty("name", name=t)
        self.skip_quals()
        return ty

    def abs_declarator(self):
        nptr = 0
        while self.peek() == "*":
            self.i += 1
            nptr += 1
            self.skip_quals()
        inner = None
        if self.peek() == "(" and self.peek(1) in ("*", "(", "["):
            self.i += 1
            inner = self.abs_declarator()
            if self.next() != ")":
                raise GenError(f"expected ')' in type '{self.s}'")
        suffixes: list[tuple] = []
        while True:
            if self.peek() == "[":
                self.i += 1
                n = None
                if self.peek() and self.peek().isdigit():
                    n = int(self.next())
                if self.next() != "]":
                    raise GenError(f"expected ']' in type '{self.s}'")
                suffixes.append(("arr", n))
            elif self.peek() == "(":
                self.i += 1
                while self.peek() != ")":
                    if self.peek() == "...":
                        self.i += 1
                    else:
                        self.parse()
                    if self.peek() == ",":
                        self.i += 1
                self.i += 1
                suffixes.append(("func", None))
            else:
                break

        def build(base: Ty) -> Ty:
            t = base
            for _ in range(nptr):
                t = Ty("ptr", to=t)
            for kind, n in reversed(suffixes):
                t = Ty("arr", to=t, n=n) if kind == "arr" else Ty("func", to=t)
            if inner:
                t = inner(t)
            return t

        return build


def parse_type(s: str) -> Ty:
    p = TypeParser(s)
    ty = p.parse()
    if p.peek() is not None:
        raise GenError(f"trailing tokens in type '{s}': {p.toks[p.i:]}")
    return ty


# ---------------------------------------------------------------------------
# Declarations
# ---------------------------------------------------------------------------

class Field:
    def __init__(self, name: str | None, ty: str, anns: list[str], bitfield: bool, where: str):
        self.name = name
        self.ty = ty
        self.anns = anns
        self.bitfield = bitfield
        self.where = where


class Rec:
    _uid = 0

    def __init__(self, kind: str, name: str | None):
        Rec._uid += 1
        self.uid = Rec._uid
        self.kind = kind
        self.name = name
        self.fields: list[Field] = []
        self.alias: str | None = None   # a typedef name for this record

    @property
    def cname(self) -> str:
        if self.name:
            return f"{self.kind} {self.name}"
        if self.alias:
            return self.alias
        raise GenError("an unnamed record is used as a descriptor type; give it a tag or a typedef name")

    @property
    def display(self) -> str:
        if self.alias and (not self.name or self.name.startswith("_")):
            return self.alias
        if self.name:
            return self.name
        if self.alias:
            return self.alias
        raise GenError("unnamed record has no display name")


_REC_HEAD = re.compile(r"\b(struct|union)(?: (\w+))? definition\s*$")


def _name_and_type(rest: str) -> tuple[str | None, str]:
    i = rest.find(" '")
    if i < 0:
        raise GenError(f"no type in AST line: {rest[:100]}")
    head = rest[:i]
    toks = head.split()
    name = None
    if toks and re.fullmatch(r"[A-Za-z_]\w*", toks[-1]) and toks[-1] not in ("implicit", "referenced", "used", "invalid"):
        name = toks[-1]
    m = re.match(r"\s*'([^']*)'(?::'([^']*)')?", rest[i:])
    if not m:
        raise GenError(f"cannot read the type in AST line: {rest[:100]}")
    return name, m.group(1)


def _dat_anns(n: Node) -> list[str]:
    out = []
    for k in n.kids:
        if k.kind == "BTFDeclTagAttr":
            s = attr_string(k)
            if s and s.startswith("dat:"):
                out.append(s[4:])
    return out


class Decls:
    def __init__(self, tu: Node):
        self.typedefs: dict[str, tuple[str, list[str]]] = {}
        self.tags: dict[tuple[str, str], Rec] = {}
        self.anon: dict[str, Rec] = {}
        self.recs: list[Rec] = []
        pending: Rec | None = None
        for n in tu.kids:
            if n.kind == "RecordDecl":
                rec = self._record(n)
                pending = rec if (rec is not None and rec.name is None) else None
            elif n.kind == "TypedefDecl":
                name, ty = _name_and_type(n.rest)
                if name is None:
                    continue
                anns = _dat_anns(n)
                m = re.search(r"\((?:unnamed|anonymous)[^)]*\)", ty)
                m2 = re.fullmatch(r"(struct|union) (\w+)", ty)
                if m and pending is not None:
                    self.anon[m.group(0)] = pending
                    pending.alias = pending.alias or name
                elif m2 and pending is not None and m2.group(2) == name and (m2.group(1), name) not in self.tags:
                    # typedef struct { ... } Name;  clang calls the type 'struct Name' (name for linkage)
                    self.tags[(m2.group(1), name)] = pending
                    pending.alias = name
                pending = None
                self.typedefs[name] = (ty, anns)
            else:
                pending = None
        # a typedef name for every record (first one wins, tagged names preferred over '_x')
        for name, (ty, _) in self.typedefs.items():
            m = re.fullmatch(r"(struct|union) (\w+)", ty)
            if m and (m.group(1), m.group(2)) in self.tags:
                rec = self.tags[(m.group(1), m.group(2))]
                if rec.alias is None or (rec.alias.startswith("_") and not name.startswith("_")):
                    rec.alias = name

    def _record(self, n: Node) -> Rec | None:
        m = _REC_HEAD.search(n.rest)
        if not m:
            return None
        rec = Rec(m.group(1), m.group(2))
        if rec.name:
            self.tags[(rec.kind, rec.name)] = rec
        self.recs.append(rec)
        pending: Rec | None = None
        for k in n.kids:
            if k.kind == "RecordDecl":
                sub = self._record(k)
                if sub is not None and sub.name is None:
                    pending = sub
            elif k.kind == "FieldDecl":
                name, ty = _name_and_type(k.rest)
                bitfield = any(c.kind == "ConstantExpr" for c in k.kids)
                am = re.search(r"\((?:unnamed|anonymous)[^)]*\)", ty)
                if am:
                    if pending is None:
                        raise GenError(f"{rec.name or '(unnamed)'}.{name}: unnamed record type without a declaration")
                    self.anon[am.group(0)] = pending
                    pending = None
                rec.fields.append(Field(name, ty, _dat_anns(k), bitfield, f"{rec.display if (rec.name or rec.alias) else '(unnamed)'}.{name}"))
        return rec


# ---------------------------------------------------------------------------
# Annotations
# ---------------------------------------------------------------------------

def _split_args(s: str) -> list[str]:
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    out.append(cur.strip())
    return out


def parse_anns(raw: list[str], where: str) -> dict:
    """['count(n)', 'if(x)'] -> {'count': 'n', 'if': 'x'}"""
    A: dict = {}
    for a in raw:
        m = re.fullmatch(r"(\w+)(?:\((.*)\))?", a, re.S)
        if not m:
            raise GenError(f"{where}: unreadable annotation 'dat:{a}'")
        name, arg = m.group(1), m.group(2)
        if name in ("count", "terminated", "if", "type"):
            if arg is None:
                raise GenError(f"{where}: dat:{name} needs an argument")
            A[name] = arg.strip()
        elif name == "terminated_at":
            parts = _split_args(arg or "")
            if len(parts) != 2:
                raise GenError(f"{where}: DAT_TERMINATED_AT takes (member, value)")
            A[name] = (parts[0], parts[1])
        elif name in ("extent", "blob", "id", "untyped", "common"):
            A[name] = True
        else:
            raise GenError(f"{where}: annotation 'dat:{name}' is not supported by the generator")
    return A


# ---------------------------------------------------------------------------
# Descriptor model
# ---------------------------------------------------------------------------

class TypeDesc:
    """One DatType."""

    def __init__(self, key, name: str, rec: Rec | None, scalar: tuple | None):
        self.key = key
        self.name = name            # DatType.name and the symbol suffix
        self.rec = rec              # record types
        self.scalar = scalar        # (cname, skind, nelem) for arrays of scalars
        self.leaves: list[Leaf] = []
        self.term: tuple[str | None, str] | None = None   # (member path or None = first leaf, value text)
        self.term_where = ""
        self.fields: list[Leaf] = []

    @property
    def symbol(self) -> str:
        return "T_" + re.sub(r"\W", "_", self.name)

    @property
    def cname(self) -> str:
        if self.rec is not None:
            return self.rec.cname
        raise GenError("scalar type has no C name")


class PtrSpec:
    def __init__(self, mode: str):
        self.mode = mode            # DP_*
        self.target: TypeDesc | None = None
        self.count: str | None = None    # C expression over `s->field`
        self.scale = 1                   # multiplies count (blob of wider elements)
        self.extent = False

    def key(self):
        return (self.mode, self.target.key if self.target else None, self.count, self.scale, self.extent)


class Leaf:
    """A described field: a scalar run or a pointer."""

    def __init__(self, path: str, name: str, kind: str, skind: str | None, n: int, cond: str | None, where: str):
        self.path = path
        self.name = name
        self.kind = kind            # 'scalar' | 'ptr'
        self.skind = skind          # DK_* for scalars
        self.n = n
        self.cond = cond            # C expression (over `s`) or None = always valid
        self.where = where
        self.ptr: PtrSpec | None = None
        self.scalar_cname: str | None = None   # element C type of a scalar run
        self.foff = self.hoff = None
        self.fsize = self.hsize = None

    def spec_key(self):
        return (self.kind, self.skind, self.n, self.ptr.key() if self.ptr else None)


DK = {(1, False, False): "DK_U8", (1, True, False): "DK_S8", (2, False, False): "DK_U16", (2, True, False): "DK_S16",
      (4, False, False): "DK_U32", (4, True, False): "DK_S32", (4, True, True): "DK_F32", (4, False, True): "DK_F32"}


def scalar_kind(ty: Ty, where: str) -> str:
    if ty.k == "float":
        if ty.size != 4:
            raise GenError(f"{where}: only 32-bit floats are supported in archives")
        return "DK_F32"
    key = (ty.size, bool(ty.signed), False)
    if key not in DK:
        raise GenError(f"{where}: unsupported scalar size {ty.size}")
    return DK[key]


class Generator:
    def __init__(self, decls: Decls, cfg: dict):
        self.d = decls
        self.cfg = cfg
        self.funcs: dict[str, str] = cfg.get("functions", {})
        self._types_cache: dict[str, Ty] = {}
        self.types: dict = {}
        self.order: list[TypeDesc] = []
        self.queue: list[TypeDesc] = []

    # ---- type resolution ---------------------------------------------------
    def parse(self, s: str) -> Ty:
        t = self._types_cache.get(s)
        if t is None:
            t = self._types_cache[s] = parse_type(s)
        return t

    def strip(self, ty: Ty, where: str) -> tuple[Ty, list[str]]:
        """Resolve typedefs/tags: returns (type, annotations of the typedefs passed)."""
        anns: list[str] = []
        while True:
            if ty.k == "name":
                td = self.d.typedefs.get(ty.name)
                if td is None:
                    raise GenError(f"{where}: unknown type name '{ty.name}'")
                anns += td[1]
                ty = self.parse(td[0])
            elif ty.k == "tag":
                if ty.tagkind == "enum":
                    return Ty("int", size=4, signed=False, cname="int"), anns
                rec = self.d.tags.get((ty.tagkind, ty.tagname))
                if rec is None:
                    raise GenError(f"{where}: {ty.tagkind} {ty.tagname} is incomplete (annotate the pointer DAT_UNTYPED, or include its header)")
                return Ty("rec", rec=rec), anns
            elif ty.k == "anon":
                if ty.tagkind == "enum":
                    return Ty("int", size=4, signed=False, cname="int"), anns
                rec = self.d.anon.get(ty.text)
                if rec is None:
                    raise GenError(f"{where}: cannot find the declaration of {ty.text}")
                return Ty("rec", rec=rec), anns
            else:
                return ty, anns

    # ---- expressions ---------------------------------------------------------
    def find_member(self, rec: Rec, name: str, where: str) -> str | None:
        """Path of field `name` as seen from inside `rec`: direct fields, anonymous members, and for a union the
        members marked DAT_COMMON (the shared prefix its conditions read)."""
        for f in rec.fields:
            if f.name == name:
                return name
            if f.name is None:
                ty, _ = self.strip(self.parse(f.ty), where)
                if ty.k == "rec":
                    sub = self.find_member(ty.rec, name, where)
                    if sub:
                        return sub
        if rec.kind == "union":
            for f in rec.fields:
                if f.name and "common" in {a.split("(")[0] for a in f.anns}:
                    ty, _ = self.strip(self.parse(f.ty), where)
                    if ty.k == "rec":
                        sub = self.find_member(ty.rec, name, where)
                        if sub:
                            return f.name + "." + sub
        return None

    _IDENT = re.compile(r"(?<![\w.])(?<!->)([A-Za-z_]\w*)")

    def xlate(self, expr: str, scopes: list[tuple[Rec, str]], where: str) -> str:
        """An annotation expression -> C over the converted host struct `s`."""
        def rep(m: re.Match) -> str:
            name = m.group(1)
            for rec, prefix in reversed(scopes):
                p = self.find_member(rec, name, where)
                if p:
                    return "s->" + (prefix + "." if prefix else "") + p
            if name in self.funcs:
                return self.funcs[name]
            return name
        return self._IDENT.sub(rep, expr)

    # ---- types ---------------------------------------------------------------
    def type_for(self, ty: Ty, where: str) -> TypeDesc:
        """TypeDesc for a stripped pointee type (record, scalar or array of scalars)."""
        if ty.k == "rec":
            key = ("rec", ty.rec.uid)
            td = self.types.get(key)
            if td is None:
                if not ty.rec.fields:
                    raise GenError(f"{where}: {ty.rec.cname} has no fields (incomplete)")
                td = TypeDesc(key, ty.rec.display, ty.rec, None)
                self._add(td)
            return td
        dims: list[int] = []
        t = ty
        while t.k == "arr":
            if t.n is None:
                raise GenError(f"{where}: pointer to an array of unknown length")
            dims.append(t.n)
            t, _ = self.strip(t.to, where)
        if t.k in ("int", "float"):
            n = 1
            for d in dims:
                n *= d
            cname = t.cname if t.k == "int" else ("float" if t.size == 4 else "double")
            key = ("sc", cname, n)
            td = self.types.get(key)
            if td is None:
                nm = cname.replace("unsigned ", "u").replace(" ", "")
                td = TypeDesc(key, nm if n == 1 else f"{nm}x{n}", None, (cname, scalar_kind(t, where), n))
                self._add(td)
            return td
        raise GenError(f"{where}: cannot describe a pointer to {ty.k}")

    def _add(self, td: TypeDesc) -> None:
        if any(o.symbol == td.symbol for o in self.order):
            raise GenError(f"two types named {td.name}")
        self.types[td.key] = td
        self.order.append(td)
        self.queue.append(td)

    def set_term(self, td: TypeDesc, spec: tuple[str | None, str], where: str) -> None:
        if td.rec is None:
            raise GenError(f"{where}: DAT_TERMINATED needs a struct element type")
        if td.term is not None and td.term != spec:
            raise GenError(f"{where}: {td.name} is terminated two ways: {td.term} (at {td.term_where}) and {spec}")
        td.term = spec
        td.term_where = where

    # ---- flattening ----------------------------------------------------------
    def describe(self, td: TypeDesc) -> None:
        if td.scalar is not None:
            return
        self.flatten_rec(td, td.rec, "", [], None, td.leaves)

    def flatten_rec(self, td: TypeDesc, rec: Rec, prefix: str, scopes: list, cond: str | None, out: list) -> None:
        scopes = scopes + [(rec, prefix)]
        if rec.kind == "struct":
            for f in rec.fields:
                A = parse_anns(f.anns, f.where)
                c = cond
                if "if" in A:
                    ctext = A["if"].strip()
                    if ctext in ("false", "0"):
                        continue
                    if ctext not in ("true", "1"):
                        e = f"({self.xlate(ctext, scopes, f.where)})"
                        c = f"{cond} && {e}" if cond else e
                self.flatten_field(td, f, A, prefix, scopes, c, out)
            return
        # union: members are tested in declaration order, the first match is valid
        prev: list[str] = []
        for f in rec.fields:
            A = parse_anns(f.anns, f.where)
            if "common" in A:
                self.flatten_field(td, f, A, prefix, scopes, cond, out)
                continue
            ctext = A.get("if")
            if ctext is not None and ctext.strip() in ("false", "0"):
                continue
            own = None if ctext is None or ctext.strip() in ("true", "1") else f"({self.xlate(ctext, scopes, f.where)})"
            parts = ([cond] if cond else []) + ([own] if own else []) + [f"!{p}" for p in prev]
            self.flatten_field(td, f, A, prefix, scopes, " && ".join(parts) if parts else None, out)
            if own is None:
                # always valid: a member after it can never match, which is never what an annotated union means
                for g in rec.fields[rec.fields.index(f) + 1:]:
                    GA = parse_anns(g.anns, g.where)
                    if "common" not in GA and str(GA.get("if", "")).strip() not in ("false", "0"):
                        raise GenError(f"{g.where}: member of a union after {f.where}, which has no DAT_IF and so always matches; "
                                       "give every member a DAT_IF (or DAT_COMMON for a shared prefix, DAT_IF(false) for a layout-only alias)")
                break
            prev.append(own)

    def flatten_field(self, td: TypeDesc, f: Field, A: dict, prefix: str, scopes: list, cond: str | None, out: list) -> None:
        where = f.where
        if f.bitfield:
            raise GenError(f"{where}: a bit-field in an archive struct (MWCC and clang allocate bits differently); describe it by hand")
        path = (prefix + "." + f.name if prefix else f.name) if f.name else prefix
        ty, tdanns = self.strip(self.parse(f.ty), where)
        dims: list[int] = []
        while ty.k == "arr":
            if ty.n is None:
                raise GenError(f"{where}: array of unknown length")
            dims.append(ty.n)
            ty, a2 = self.strip(ty.to, where)
            tdanns += a2
        if ty.k in ("int", "float"):
            n = 1
            for d in dims:
                n *= d
            kind = scalar_kind(ty, where)
            leaf = Leaf(path, path, "scalar", kind, n, cond, where)
            leaf.scalar_cname = ty.cname if ty.k == "int" else "float"
            out.append(leaf)
        elif ty.k == "rec":
            idxs = list(itertools.product(*[range(d) for d in dims])) if dims else [()]
            for idx in idxs:
                sub = path + "".join(f"[{i}]" for i in idx)
                self.flatten_rec(td, ty.rec, sub, scopes, cond, out)
        elif ty.k == "ptr":
            idxs = list(itertools.product(*[range(d) for d in dims])) if dims else [()]
            for idx in idxs:
                sub = path + "".join(f"[{i}]" for i in idx)
                leaf = Leaf(sub, sub, "ptr", None, 1, cond, where)
                leaf.ptr = self.classify_ptr(ty, parse_anns(f.anns + tdanns, where), scopes, where)
                out.append(leaf)
        else:
            raise GenError(f"{where}: unsupported member type '{f.ty}'")

    def classify_ptr(self, pty: Ty, A: dict, scopes: list, where: str) -> PtrSpec:
        if "id" in A:
            return PtrSpec("DP_ID")
        if "untyped" in A:
            return PtrSpec("DP_UNTYPED")
        pointee, pd = self.strip(pty.to, where)
        P = parse_anns(pd, where)          # annotations of the typedefs of the pointee (HSD_ImageData, HSD_EnvelopeList)
        count = A.get("count")
        count_c = self.xlate(count, scopes, where) if count else None

        if "type" in A:
            named = Ty("name", name=A["type"]) if A["type"] in self.d.typedefs else None
            if named is None:
                named = Ty("tag", tagkind="struct", tagname=A["type"])
            pointee, _ = self.strip(named, where)
        if pointee.k == "func":
            return PtrSpec("DP_UNTYPED")
        blob = "blob" in A or "blob" in P
        if pointee.k == "void" or (pointee.k == "int" and pointee.size == 1 and pointee.cname != "char"):
            if pointee.k == "void" and not (blob or count or "extent" in A):
                return PtrSpec("DP_UNTYPED")      # nothing says what a bare void* refers to
            blob = True
        if pointee.k == "int" and pointee.size == 1 and pointee.cname == "char" and not blob:
            return PtrSpec("DP_STRING")
        if blob:
            sp = PtrSpec("DP_BLOB")
            width = 1
            if pointee.k in ("int", "float"):
                width = pointee.size
            sp.count, sp.scale, sp.extent = count_c, width, "extent" in A
            if "terminated" in A or "terminated_at" in A:
                raise GenError(f"{where}: DAT_TERMINATED on a blob")
            return sp

        if pointee.k == "ptr":            # array of pointers
            inner, _ipd = self.strip(pointee.to, where)
            if "terminated" in A and A["terminated"].strip() not in ("0", "NULL"):
                raise GenError(f"{where}: an array of pointers ends with NULL, not {A['terminated']}")
            if inner.k in ("rec", "int", "float", "arr"):
                if inner.k == "int" and inner.size == 1 or inner.k == "void":
                    sp = PtrSpec("DP_PTR_ARRAY")   # raw pointers (index lists)
                    sp.count = count_c
                    return sp
                target = self.type_for(inner, where)
                if "terminated" in P or "terminated_at" in P:   # the pointee is a typedef'd pointer carrying DAT_TERMINATED
                    sp = PtrSpec("DP_PTR_ARRAY_OF_ARRAYS")
                    sp.target, sp.count = target, count_c
                    self.set_term(target, self.term_spec(P), where)
                    return sp
                sp = PtrSpec("DP_PTR_ARRAY")
                sp.target, sp.count = target, count_c
                return sp
            if inner.k == "void" or inner.k == "func":
                sp = PtrSpec("DP_PTR_ARRAY")
                sp.count = count_c
                return sp
            raise GenError(f"{where}: cannot describe a pointer to a pointer to {inner.k}")

        if pointee.k in ("rec", "int", "float", "arr"):
            target = self.type_for(pointee, where)
            array = count or "extent" in A or "terminated" in A or "terminated_at" in A
            sp = PtrSpec("DP_OBJ_ARRAY" if array else "DP_OBJ")
            sp.target, sp.count, sp.extent = target, count_c, "extent" in A
            if "terminated" in A or "terminated_at" in A:
                self.set_term(target, self.term_spec(A), where)
            return sp
        raise GenError(f"{where}: cannot describe a pointer to {pointee.k}")

    @staticmethod
    def term_spec(A: dict) -> tuple[str | None, str]:
        if "terminated_at" in A:
            return (A["terminated_at"][0], A["terminated_at"][1])
        return (None, A["terminated"])

    # ---- the whole job -------------------------------------------------------
    def root_type(self, name: str) -> TypeDesc:
        ty = Ty("name", name=name) if name in self.d.typedefs else Ty("tag", tagkind="struct", tagname=name)
        ty, _ = self.strip(ty, f"root {name}")
        if ty.k != "rec":
            raise GenError(f"root {name} is not a struct")
        return self.type_for(ty, f"root {name}")

    def build(self, roots: list[str]) -> None:
        self.roots = [self.root_type(r) for r in roots]
        while self.queue:
            td = self.queue.pop(0)
            self.describe(td)


# ---------------------------------------------------------------------------
# Layout probes (offsetof/sizeof evaluated by clang)
# ---------------------------------------------------------------------------

class Probe:
    def __init__(self):
        self.items: list[str] = []
        self.index: dict[str, int] = {}

    def add(self, expr: str) -> int:
        i = self.index.get(expr)
        if i is None:
            i = self.index[expr] = len(self.items)
            self.items.append(expr)
        return i

    def source(self, includes: str) -> str:
        lines = [includes, "enum {"]
        for i, e in enumerate(self.items):
            lines.append(f"    DATP_{i} = {e},")
        lines.append("};")
        return "\n".join(lines) + "\n"

    @staticmethod
    def parse(text: str, n: int) -> list[int]:
        vals: dict[int, int] = {}
        cur = None
        for line in text.splitlines():
            m = re.match(r"Dumping DATP_(\d+):", line)
            if m:
                cur = int(m.group(1))
                continue
            m = re.search(r"value: Int (-?\d+)", line)
            if m and cur is not None and cur not in vals:
                vals[cur] = int(m.group(1))
        missing = [i for i in range(n) if i not in vals]
        if missing:
            raise GenError(f"probe: clang printed no value for {len(missing)} of {n} items (first: {missing[:5]})")
        return [vals[i] for i in range(n)]


# ---------------------------------------------------------------------------
# clang driver
# ---------------------------------------------------------------------------

DEFINES = ["-DTARGET_PC=1", "-DAURORA=1", "-DVERSION_GYFEA4", "-DBUILD_VERSION=0", "-DNDEBUG=1", "-D_CRT_SECURE_NO_WARNINGS", "-DDAT_ANNOTATIONS"]


# The two layouts: "gc" (the GameCube's file layout) and "host" (the layout of this build). On Windows both are clang's MSVC targets.
# Elsewhere (the Linux build, docs/linux.md) the host is the build machine's own x86_64 triple, and the GameCube layout comes
# from i686 Linux with -malign-double: 8-byte doubles and long longs in structs, as in the MSVC i686 layout and the PowerPC EABI (no
# Windows headers there). glibc's 32-bit headers need gnu/stubs-32.h, which only the multilib package installs; a shim with an empty
# one is placed after the system include path (-idirafter), so an installed copy still wins.
def target_args(target: str, scratch: Path) -> tuple[str, list[str]]:
    if os.name == "nt":
        return ("i686-pc-windows-msvc" if target == "gc" else "x86_64-pc-windows-msvc"), []
    if target == "host":
        return "x86_64-pc-linux-gnu", []
    shim = scratch / "i686_shim"
    stub = shim / "gnu" / "stubs-32.h"
    if not stub.exists():
        stub.parent.mkdir(parents=True, exist_ok=True)
        stub.write_text("/* gen_dat_types.py: stand-in for glibc's 32-bit stubs header (layout probes only, nothing is linked) */\n",
                        encoding="utf-8")
    extra = ["-malign-double", "-idirafter", str(shim)]
    # without the i386 multiarch headers, the x86_64 ones serve (glibc's x86 bits headers cover both word sizes)
    multiarch = Path("/usr/include/x86_64-linux-gnu")
    if not Path("/usr/include/i386-linux-gnu").is_dir() and multiarch.is_dir():
        extra += ["-idirafter", str(multiarch)]
    return "i686-pc-linux-gnu", extra


def target_name(target: str) -> str:
    triple, extra = target_args(target, Path("."))
    return " ".join([triple, *[a for a in extra if a.startswith("-malign")]])


def find_clang(explicit: str | None) -> str:
    cands = []
    if explicit:
        p = Path(explicit)
        cands += [p, p.with_name("clang.exe"), p.with_name("clang")]
    cands += [Path(r"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin\clang.exe"),
              Path(r"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin\clang.exe")]
    for c in cands:
        if c.name.lower().startswith("clang") and not c.name.lower().startswith("clang-cl") and c.exists():
            return str(c)
    from shutil import which
    w = which("clang")
    if w:
        return w
    raise GenError("clang not found; pass --clang <path to clang.exe>")


class Clang:
    def __init__(self, clang: str, include_dirs: list[str], prelude: str, env: dict):
        self.clang = clang
        self.env = env
        # -fms-compatibility is what clang-cl implies on Windows; the Linux build compiles with -fms-extensions only (CMakeLists.txt)
        ms = ["-fms-extensions", "-fms-compatibility"] if os.name == "nt" else ["-fms-extensions"]
        self.base = ["-x", "c", "-std=gnu11", *ms, "-Wno-everything", "-fno-color-diagnostics",
                     "-Wno-implicit-function-declaration", *DEFINES, "-include", prelude]
        for d in include_dirs:
            self.base += ["-I", d]

    def ast(self, target: str, src: Path, filt: str | None = None) -> str:
        triple, extra = target_args(target, src.parent)
        cmd = [self.clang, f"--target={triple}", *extra, *self.base, "-fsyntax-only", "-Xclang", "-ast-dump"]
        if filt:
            cmd += ["-Xclang", f"-ast-dump-filter={filt}"]
        cmd.append(str(src))
        r = subprocess.run(cmd, capture_output=True, env=self.env)
        out = r.stdout.decode("utf-8", "replace")
        if r.returncode != 0:
            raise GenError(f"clang failed on {src} for {target}:\n{r.stderr.decode('utf-8', 'replace')[:3000]}")
        return out


# ---------------------------------------------------------------------------
# Emission
# ---------------------------------------------------------------------------

def c_str(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def coalesce(leaves: list[Leaf]) -> list[Leaf]:
    """Merge neighbouring scalar runs of one kind and condition that are contiguous in both layouts."""
    out: list[Leaf] = []
    for lf in leaves:
        if out:
            p = out[-1]
            if (p.kind == "scalar" and lf.kind == "scalar" and p.skind == lf.skind and p.cond == lf.cond and p.n + lf.n <= 255
                    and p.foff + p.fsize == lf.foff and p.hoff + p.hsize == lf.hoff and p.scalar_cname == lf.scalar_cname):
                p.n += lf.n
                p.fsize += lf.fsize
                p.hsize += lf.hsize
                p.name = p.name.split("..")[0] + ".." + lf.name
                continue
        out.append(lf)
    return out


def merge_duplicates(leaves: list[Leaf]) -> list[Leaf]:
    """Union members that describe the same bytes the same way become one field valid under either condition."""
    out: list[Leaf] = []
    seen: dict[tuple, Leaf] = {}
    for lf in leaves:
        k = (lf.foff, lf.hoff, lf.fsize, lf.spec_key())
        p = seen.get(k)
        if p is None:
            seen[k] = lf
            out.append(lf)
            continue
        if p.cond is None or lf.cond is None:
            p.cond = None
        elif p.cond != lf.cond:
            p.cond = f"({p.cond}) || ({lf.cond})"
    return out


class Emitter:
    def __init__(self, gen: Generator, headers: list[str], probes_f: dict, probes_h: dict, probe_ix: dict, cfg: dict):
        self.g = gen
        self.headers = headers
        self.pf = probes_f
        self.ph = probes_h
        self.ix = probe_ix
        self.cfg = cfg
        self.fn_defs: list[str] = []
        self.fn_seen: dict[tuple, str] = {}

    def pv(self, table: dict, expr: str) -> int:
        return table[self.ix[expr]]

    def fn(self, td: TypeDesc, kind: str, expr: str) -> str:
        k = (td.symbol, kind, expr)
        if k in self.fn_seen:
            return self.fn_seen[k]
        name = f"{kind}_{td.name}_{sum(1 for x in self.fn_seen if x[0] == td.symbol and x[1] == kind)}"
        name = re.sub(r"\W", "_", name)
        self.fn_seen[k] = name
        self.fn_defs.append(
            f"static int {name}(const void* p)\n{{\n    const {td.cname}* s = (const {td.cname}*)p;\n    return (int)({expr});\n}}\n")
        return name

    def layout(self, td: TypeDesc) -> None:
        """Fill offsets and sizes of the leaves from the probes, then coalesce and merge."""
        if td.scalar is not None:
            return
        for lf in td.leaves:
            off = f"__builtin_offsetof({td.cname}, {lf.path})"
            sz = f"sizeof((({td.cname}*)0)->{lf.path})"
            lf.foff, lf.hoff = self.pv(self.pf, off), self.pv(self.ph, off)
            lf.fsize, lf.hsize = self.pv(self.pf, sz), self.pv(self.ph, sz)
            if lf.kind == "scalar" and lf.fsize != lf.hsize:
                raise GenError(f"{lf.where}: scalar is {lf.fsize} bytes in the GameCube layout and {lf.hsize} bytes on the host")
            if lf.kind == "ptr" and lf.fsize != 4:
                raise GenError(f"{lf.where}: pointer is {lf.fsize} bytes in the GameCube layout")
        leaves = merge_duplicates(td.leaves)
        td.fields = coalesce(leaves)

    def emit(self) -> tuple[str, str, str]:
        g = self.g
        body: list[str] = []
        for td in g.order:
            if td.scalar is not None:
                cname, kind, n = td.scalar
                body.append(f"static const DatField F_{td.name}[] = {{\n    {{ 0, 0, {kind}, {n}, 0, NULL, NULL, NULL, {c_str('v')}, 0 }},\n}};")
                body.append(f"const DatType {td.symbol} = {{ {c_str(td.name)}, sizeof({cname}) * {n}, sizeof({cname}) * {n}, F_{td.name}, 1, NULL }};\n")
                continue
            self.layout(td)
            rows: list[str] = []
            for lf in td.fields:
                cond = f"{self.fn(td, 'cond', lf.cond)}" if lf.cond else "NULL"
                hoff = f"offsetof({td.cname}, {lf.path})"
                if lf.kind == "scalar":
                    rows.append(f"    {{ 0x{lf.foff:X}, (uint16_t){hoff}, {lf.skind}, {lf.n}, 0, NULL, NULL, {cond}, {c_str(lf.name)}, 0 }},")
                else:
                    sp = lf.ptr
                    tgt = f"&{sp.target.symbol}" if sp.target else "NULL"
                    cnt = "NULL"
                    if sp.count:
                        e = sp.count if sp.scale == 1 else f"({sp.count}) * {sp.scale}"
                        cnt = self.fn(td, "count", e)
                    rows.append(f"    {{ 0x{lf.foff:X}, (uint16_t){hoff}, DK_PTR, 1, {sp.mode}, {tgt}, {cnt}, {cond}, {c_str(lf.name)}, {1 if sp.extent else 0} }},")
            isend = "NULL"
            if td.term is not None:
                member, value = td.term
                if member is None:
                    member = self.first_leaf(td.rec)
                off = self.pv(self.pf, f"__builtin_offsetof({td.cname}, {member})")
                w = self.pv(self.pf, f"sizeof((({td.cname}*)0)->{member})")
                isend = f"isend_{td.name}"
                self.fn_defs.append(f"static int {isend}(const uint8_t* e)\n{{\n    return dat_rd_be(e + 0x{off:X}, {w}) == ((uint32_t)({value}) & {'0xFFFFFFFFu' if w == 4 else '0xFFFFu' if w == 2 else '0xFFu'});\n}}\n")
            body.append(f"static const DatField F_{td.name}[] = {{\n" + "\n".join(rows) + "\n};")
            fsize = self.pv(self.pf, f"sizeof({td.cname})")
            body.append(f"const DatType {td.symbol} = {{ {c_str(td.name)}, 0x{fsize:X}, (uint16_t)sizeof({td.cname}), F_{td.name}, (int)(sizeof(F_{td.name}) / sizeof(F_{td.name}[0])), {isend} }};\n")

        src = ["/* Generated by tools/gen_dat_types.py from the DAT_* annotations of the decomp headers. Do not edit.",
               f" * The GameCube layout (file offsets, struct sizes) was evaluated by clang for {target_name('gc')}; the host",
               " * layout is left to this compiler (offsetof/sizeof). */",
               '#include <stddef.h>', '#include <stdint.h>', "",
               *[f"#include <{h}>" for h in self.headers], "", '#include "dat_convert.h"', '#include "dat_gen_support.h"', '#include "dat_types_gen.h"', ""]
        src += self.fn_defs     # the condition/count/terminator functions the tables below point at
        src += body
        src += ["const DatType* const dat_all_types[] = {", *[f"    &{t.symbol}," for t in g.order], "};",
                f"const int dat_all_types_count = {len(g.order)};", ""]

        hdr = ["/* Generated by tools/gen_dat_types.py. Do not edit. */", "#ifndef PORT_DAT_TYPES_GEN_H", "#define PORT_DAT_TYPES_GEN_H", "",
               '#include "dat_convert.h"', "",
               *[f"extern const DatType {t.symbol};" for t in g.order], "",
               "/* every type, scalar helper types included (dat_selfcheck takes this list) */",
               "extern const DatType* const dat_all_types[];", "extern const int dat_all_types_count;", "", "#endif", ""]
        return "\n".join(src), "\n".join(hdr), self.listing()

    @staticmethod
    def first_leaf(rec: Rec) -> str:
        f = rec.fields[0]
        if f.name is None:
            raise GenError(f"{rec.display}: a terminated array whose element starts with an anonymous member")
        return f.name

    def listing(self) -> str:
        out = []
        for td in self.g.order:
            if td.scalar is not None:
                out.append(f"{td.name}: scalar array of {td.scalar[2]} x {td.scalar[0]}")
                continue
            out.append(f"{td.name} ({td.cname}): file size 0x{self.pv(self.pf, f'sizeof({td.cname})'):X}" + (f", terminated by {td.term}" if td.term else ""))
            for lf in td.fields:
                if lf.kind == "scalar":
                    d = f"{lf.skind[3:]} x{lf.n}"
                else:
                    sp = lf.ptr
                    d = sp.mode[3:].lower() + (f" -> {sp.target.name}" if sp.target else "") + (f" count[{sp.count}]" + (f" x{sp.scale} bytes" if sp.scale != 1 else "") if sp.count else "") + (" extent" if sp.extent else "")
                out.append(f"  +0x{lf.foff:03X} (host +0x{lf.hoff:03X}) {lf.name}: {d}" + (f"   if {lf.cond}" if lf.cond else ""))
            out.append("")
        return "\n".join(out)


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------

def include_block(headers: list[str]) -> str:
    return "\n".join(f"#include <{h}>" for h in headers) + "\n"


_ENV: dict | None = None


def build_env() -> dict:
    """The environment clang needs to find the MSVC headers: the caller's when it already has one (a developer
    prompt, a CMake build), else the one vcvarsall.bat sets up (captured once, see vcenv.py)."""
    global _ENV
    if _ENV is None:
        env = dict(os.environ)
        if os.name == "nt" and "INCLUDE" not in env:
            sys.path.insert(0, str(HERE))
            from vcenv import msvc_env
            env = msvc_env("x64")
        _ENV = env
    return _ENV


def generate(config: Path, out_dir: Path, aurora: str, clang_path: str | None, include_dirs: list[str] = (),
             keep_probes: bool = False) -> tuple[Generator, str]:
    """Run the whole pipeline; writes dat_types_gen.c/.h to out_dir and returns the generator and a readable listing."""
    cfg = tomllib.loads(Path(config).read_text(encoding="utf-8"))
    headers = cfg["headers"]
    roots = cfg["roots"]
    out_dir.mkdir(parents=True, exist_ok=True)

    env = build_env()
    inc = [str(PORT_ROOT / "include")]
    if aurora:
        inc.append(str(Path(aurora) / "include"))
    inc += [str(REPO / "src"), str(REPO / "include"), str(REPO / "src/sysdolphin/baselib"), *include_dirs]
    clang = Clang(find_clang(clang_path), inc, str(PORT_ROOT / "include/port_prelude.h"), env)

    inc_text = include_block(headers)
    root_tu = out_dir / "dat_roots.c"
    root_tu.write_text(inc_text, encoding="utf-8")
    tu = parse_ast(clang.ast("host", root_tu))
    decls = Decls(tu)
    gen = Generator(decls, cfg)
    gen.build(roots)

    # layout probes for the GameCube (i686) and the host (x64) layouts
    probe = Probe()
    for td in gen.order:
        if td.scalar is not None:
            continue
        probe.add(f"sizeof({td.cname})")
        for lf in td.leaves:
            probe.add(f"__builtin_offsetof({td.cname}, {lf.path})")
            probe.add(f"sizeof((({td.cname}*)0)->{lf.path})")
        if td.term:
            member = td.term[0] or Emitter.first_leaf(td.rec)
            probe.add(f"__builtin_offsetof({td.cname}, {member})")
            probe.add(f"sizeof((({td.cname}*)0)->{member})")
    probe_tu = out_dir / "dat_probe.c"
    probe_tu.write_text(probe.source(inc_text), encoding="utf-8")
    pf = Probe.parse(clang.ast("gc", probe_tu, "DATP_"), len(probe.items))
    ph = Probe.parse(clang.ast("host", probe_tu, "DATP_"), len(probe.items))

    em = Emitter(gen, headers, pf, ph, probe.index, cfg)
    c_src, h_src, listing = em.emit()
    (out_dir / "dat_types_gen.c").write_text(c_src, encoding="utf-8", newline="\n")
    (out_dir / "dat_types_gen.h").write_text(h_src, encoding="utf-8", newline="\n")
    if not keep_probes:
        for p in (root_tu, probe_tu):
            try:
                p.unlink()
            except OSError:
                pass
    return gen, listing


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--config", default=str(HERE / "dat_types.toml"))
    ap.add_argument("--out-dir", required=True, help="where dat_types_gen.c/.h are written")
    ap.add_argument("--aurora", default=os.environ.get("PORT_AURORA_DIR", ""), help="Aurora checkout (its include/ supplies the SDK headers)")
    ap.add_argument("--clang", help="clang.exe (default: the one of Visual Studio, else PATH)")
    ap.add_argument("--include-dir", action="append", default=[], help="extra include directory (after the port's and the decomp's)")
    ap.add_argument("--listing", help="also write a readable listing of every descriptor")
    ap.add_argument("--keep-probes", action="store_true", help="keep the temporary translation units in the output directory")
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    gen, listing = generate(Path(args.config), out_dir, args.aurora, args.clang, args.include_dir, args.keep_probes)
    if args.listing:
        Path(args.listing).write_text(listing, encoding="utf-8", newline="\n")
    print(f"gen_dat_types: {len(gen.order)} types from {len(gen.roots)} roots -> {out_dir}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except GenError as e:
        print(f"gen_dat_types: error: {e}", file=sys.stderr)
        sys.exit(1)
