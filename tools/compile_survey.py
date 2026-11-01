#!/usr/bin/env python3
"""Compile survey: try to compile the decomp's game and HSD units natively.

Runs `clang -fsyntax-only` (or -c with --obj) over src/game/*.c and
src/sysdolphin/baselib/*.c with an MSVC-targeting clang, collects every
diagnostic, buckets the errors by message, and writes a summary. It never edits
decomp sources: all adaptation is done by flags and by shim headers under
port/include.

Examples:
  python tools/compile_survey.py --arch x64 --headers decomp
  python tools/compile_survey.py --arch x86 --headers port --obj build/port-obj
"""
import argparse
import collections
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from vcenv import msvc_env  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))
from port_paths import DECOMP_ROOT, PORT_ROOT  # noqa: E402
REPO = DECOMP_ROOT
CLANG = r"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin\clang.exe"

DIAG = re.compile(r"^(?P<file>.+?):(?P<line>\d+):(?P<col>\d+): (?P<sev>error|warning): (?P<msg>.*?)(?: \[(?P<flag>-W[\w-]+)\])?$")


def sources(which: str):
    game = sorted((REPO / "src/game").glob("*.c"))
    hsd = sorted((REPO / "src/sysdolphin/baselib").glob("*.c"))
    return {"game": game, "hsd": hsd, "all": game + hsd}[which]


def normalise(msg: str) -> str:
    msg = re.sub(r"'[^']*'", "'X'", msg)
    msg = re.sub(r"\b\d+\b", "N", msg)
    return msg


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--arch", choices=["x64", "x86"], default="x64")
    ap.add_argument("--headers", choices=["decomp", "port", "aurora"], default="decomp",
                    help="decomp: only include/ and src/; port: port/include shims first; "
                         "aurora: port/include, then Aurora's include/, then the decomp's")
    ap.add_argument("--aurora", default=str(PORT_ROOT / "build/port-eval/aurora"),
                    help="Aurora source checkout (for --headers aurora)")
    ap.add_argument("--files", choices=["game", "hsd", "all"], default="all")
    ap.add_argument("--obj", help="compile to objects in this directory instead of -fsyntax-only")
    ap.add_argument("--define", action="append", default=[])
    ap.add_argument("--only", action="append", default=[], help="substring filter on file names")
    ap.add_argument("--limit", type=int, default=6, help="example lines per error bucket")
    ap.add_argument("--out", help="write the full diagnostics to this file")
    ap.add_argument("--warn", action="append", default=[],
                    help="also collect this warning (e.g. pointer-to-int-cast); 'ptr' = the 64-bit set")
    args = ap.parse_args()
    warn_flags = []
    for w in args.warn:
        if w == "ptr":
            warn_flags += ["pointer-to-int-cast", "int-to-pointer-cast", "int-to-void-pointer-cast",
                           "pointer-to-enum-cast", "shorten-64-to-32", "int-conversion",
                           "incompatible-pointer-types", "pointer-sign", "sign-compare-skip"]
        else:
            warn_flags.append(w)
    warn_flags = [w for w in warn_flags if w != "sign-compare-skip"]

    env = msvc_env(args.arch)
    target = "x86_64-pc-windows-msvc" if args.arch == "x64" else "i686-pc-windows-msvc"
    flags = [
        f"--target={target}", "-x", "c", "-std=gnu11", "-fms-extensions", "-fms-compatibility",
        "-ferror-limit=0", "-fno-color-diagnostics", "-fno-caret-diagnostics",
        "-fdiagnostics-absolute-paths", "-Wno-everything",
        "-Wno-error", "-fno-diagnostics-show-note-include-stack",
        "-DTARGET_PC=1", "-DVERSION_GYFEA4", "-DBUILD_VERSION=0", "-DNDEBUG=1",
        "-D_CRT_SECURE_NO_WARNINGS",
    ]
    inc = []
    if args.headers in ("port", "aurora"):
        inc.append(str(PORT_ROOT / "include"))
        flags += ["-include", str(PORT_ROOT / "include/port_prelude.h")]
    if args.headers == "aurora":
        inc.append(str(Path(args.aurora) / "include"))
        flags.append("-DAURORA")
    inc += [str(REPO / "src"), str(REPO / "include")]
    for i in inc:
        flags += ["-I", i]
    for d in args.define:
        flags.append(f"-D{d}")
    for w in warn_flags:
        flags.append(f"-W{w}")

    warns = collections.Counter()
    warn_examples = collections.defaultdict(list)
    warn_files = collections.defaultdict(collections.Counter)
    errs = collections.Counter()
    examples = collections.defaultdict(list)
    per_file = {}
    out_lines = []
    files = [f for f in sources(args.files) if not args.only or any(o in f.name for o in args.only)]
    for f in files:
        cmd = [CLANG] + flags
        if args.obj:
            # Mirror the source tree: src/game/fog.c and src/sysdolphin/baselib/fog.c must not share fog.o.
            try:
                rel = f.resolve().relative_to(REPO / "src")
            except ValueError:
                rel = Path(f.name)
            obj = Path(args.obj) / rel.with_suffix(".o")
            obj.parent.mkdir(parents=True, exist_ok=True)
            cmd += ["-c", "-o", str(obj)]
        else:
            cmd += ["-fsyntax-only"]
        cmd.append(str(f))
        r = subprocess.run(cmd, capture_output=True, text=True, env=env, cwd=REPO)
        text = r.stderr + r.stdout
        n_err = 0
        seen = set()
        for line in text.splitlines():
            m = DIAG.match(line.strip())
            if not m:
                continue
            key = (m["file"], m["line"], m["msg"])
            if key in seen:
                continue
            seen.add(key)
            if m["sev"] == "warning":
                flag = m["flag"] or "(none)"
                warns[flag] += 1
                warn_files[flag][f.name] += 1
                if len(warn_examples[flag]) < args.limit:
                    try:
                        rel = str(Path(m["file"]).resolve().relative_to(REPO))
                    except Exception:
                        rel = m["file"]
                    warn_examples[flag].append(f"{rel}:{m['line']}: {m['msg']}")
                out_lines.append(line)
                continue
            n_err += 1
            b = normalise(m["msg"])
            errs[b] += 1
            if len(examples[b]) < args.limit:
                rel = m["file"]
                try:
                    rel = str(Path(m["file"]).resolve().relative_to(REPO))
                except Exception:
                    pass
                examples[b].append(f"{rel}:{m['line']}: {m['msg']}")
            out_lines.append(line)
        per_file[f.name] = (n_err, r.returncode)
    ok = [n for n, (e, rc) in per_file.items() if rc == 0]
    bad = {n: e for n, (e, rc) in per_file.items() if rc != 0}
    print(f"arch={args.arch} headers={args.headers} files={len(files)} clean={len(ok)} failing={len(bad)}")
    print("failing files (error count):")
    for n, e in sorted(bad.items(), key=lambda kv: -kv[1]):
        print(f"  {n:28s} {e}")
    print("\nerror buckets:")
    for b, c in errs.most_common(60):
        print(f"{c:6d}  {b}")
        for ex in examples[b][:args.limit]:
            print(f"          {ex}")
    if warns:
        print("\nwarning buckets (unique file:line:message):")
        for fl, c in warns.most_common():
            top = ", ".join(f"{n}:{k}" for n, k in warn_files[fl].most_common(6))
            print(f"{c:6d}  {fl}   [{top}]")
            for ex in warn_examples[fl][:args.limit]:
                print(f"          {ex}")
    if args.out:
        Path(args.out).write_text("\n".join(out_lines), encoding="utf-8")


if __name__ == "__main__":
    main()
