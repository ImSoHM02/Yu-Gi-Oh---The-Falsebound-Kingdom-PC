#!/usr/bin/env python3
"""Link census: which symbols do the host-compiled decomp units reference that
nothing defines yet?

  link_census.py <build dir of port/CMakeLists.txt>

Reads the objects of the decomp libraries (decomp_game, decomp_sound), the port libraries
(port_glue, port_sdk, port_runtime, port_menu, port_dol_data, port_dat), the objects of the yugioh_fk target itself
(pc_main.c, crash_handler.c) and the Aurora static libraries with llvm-nm and
classifies every symbol the decomp and port objects reference but nothing defines:
  fn_*/lbl_*   decomp symbols whose unit is not decompiled yet (functions, data)
  sdk-aurora   SDK name that Aurora defines
  sdk-missing  SDK-looking name that Aurora does not define (needs a port shim)
  hsd          HSD/ps* names (baselib symbols not in the compiled set)
  libc         C runtime (names the MSVC runtime import libraries export, or a known libc name)
  sdl          SDL_* (SDL3, which Aurora links; the port's input code and self test call it directly)
  other
Exit status 0 when nothing is missing (no decomp-fn, decomp-data, sdk-missing, hsd or other symbol), 1
otherwise. The real test is `cmake --build <build dir> --target yugioh_fk` (it links); the census says
what is missing without waiting for the linker to list it.
"""
import collections
import re
import subprocess
import sys
from pathlib import Path

NM = r"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin\llvm-nm.exe"

SDK_PREFIX = re.compile(r"^(GX|VI|OS|CARD|DVD|PAD|AI|AR|ARQ|AX|AXFX|DSP|MTX|PSMTX|C_MTX|C_VEC|PSVEC|VEC|SI|EXI|DB|THP|SND|HIO|MIX|SYN|SEQ|PPC|LC|DC|IC|FS|CARD)[A-Z_0-9a-z]*$")


def nm(args, paths):
    out = []
    for p in paths:
        r = subprocess.run([NM, "-g", "--no-demangle", *args, str(p)], capture_output=True, text=True)
        out.append(r.stdout)
    return "\n".join(out)


def parse_defined(text):
    s = set()
    for line in text.splitlines():
        parts = line.split()
        if len(parts) >= 2 and len(parts[1]) == 1 and parts[1] in "TtDdBbRrSsCcWwVvAaIi":
            s.add(parts[0])
    return s


def parse_undefined(text):
    s = set()
    for line in text.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1] in ("U", "w", "v"):
            s.add(parts[0])
    return s


DECOMP_LIBS = ("decomp_game", "decomp_sound")
PORT_LIBS = ("port_glue", "port_sdk", "port_runtime", "port_menu", "port_dol_data", "port_dat", "yugioh_fk")  # yugioh_fk: the exe's own objects
CRT_LIBS = ("ucrt.lib", "msvcrt.lib", "vcruntime.lib", "oldnames.lib", "legacy_stdio_definitions.lib")


def crt_symbols():
    """Symbols exported by the MSVC runtime import libraries of the compiler environment."""
    try:
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from vcenv import msvc_env
        lib_dirs = msvc_env("x64").get("LIB", "").split(";")
    except (SystemExit, ImportError):
        return set()
    libs = [Path(d) / n for d in lib_dirs if d for n in CRT_LIBS if (Path(d) / n).is_file()]
    return parse_defined(nm(["--format=posix"], libs)) | {n[len("__imp_"):] for n in
                                                          parse_defined(nm(["--format=posix"], libs))
                                                          if n.startswith("__imp_")}


def main():
    build = Path(sys.argv[1])
    objs = [o for lib in DECOMP_LIBS for o in (build / f"CMakeFiles/{lib}.dir").rglob("*.obj")]
    glue = [o for lib in PORT_LIBS for o in (build / f"CMakeFiles/{lib}.dir").rglob("*.obj")]
    aurora_libs = list((build / "aurora").glob("*.lib")) + list((build / "aurora" / "extern").glob("imgui*.lib"))  # Dear ImGui, for port_menu
    print(f"{len(objs)} decomp objects, {len(glue)} port objects, {len(aurora_libs)} Aurora libs")
    crt = crt_symbols()

    defined = set()
    undefined = set()
    per_unit_undef = collections.defaultdict(set)
    for o in objs:
        t = nm(["--format=posix"], [o])
        defined |= parse_defined(t)
        u = parse_undefined(nm(["--undefined-only", "--format=posix"], [o]))
        per_unit_undef[o.name] = u
        undefined |= u
    for o in glue:
        undefined |= parse_undefined(nm(["--undefined-only", "--format=posix"], [o]))
    glue_def = parse_defined(nm(["--format=posix"], glue))
    aurora_def = parse_defined(nm(["--format=posix"], aurora_libs))
    undef = sorted(undefined - defined - glue_def)

    cls = collections.defaultdict(list)
    for s in undef:
        n = s.lstrip("_") if s.startswith("__imp_") is False else s
        if re.match(r"^(fn_[0-9A-Fa-f]{8}|lbl_[0-9A-Fa-f]{8}|sub_|g_)", s):
            cls["decomp-fn" if s.startswith("fn_") else "decomp-data"].append(s)
        elif s in aurora_def:
            cls["sdk-aurora"].append(s)
        elif re.match(r"^(HSD|hsd|ps[A-Z]|_hsd)", s):
            cls["hsd"].append(s)
        elif SDK_PREFIX.match(s):
            cls["sdk-missing"].append(s)
        elif s.startswith("SDL_"):
            cls["sdl"].append(s)
        elif s in crt or re.match(r"^\?.*@std@@", s):  # the C++ standard library (std::vector growth in the menu code)
            cls["libc"].append(s)
        elif s.startswith("__imp_") or s in ("memcpy", "memset", "memmove", "strlen", "strcmp", "strncmp",
                                              "strcpy", "strncpy", "strcat", "memcmp", "rand", "srand",
                                              "sinf", "cosf", "tanf", "atan2f", "acosf", "asinf", "sqrtf",
                                              "powf", "floorf", "fmodf", "expf", "logf", "sin", "cos", "abs",
                                              "malloc", "free", "sprintf", "printf", "fabsf", "__chkstk",
                                              "_fltused", "atan", "atanf", "ceilf", "sqrt", "pow", "atan2"):
            cls["libc"].append(s)
        else:
            cls["other"].append(s)

    for k in ("decomp-fn", "decomp-data", "sdk-aurora", "sdk-missing", "hsd", "libc", "sdl", "other"):
        v = cls.get(k, [])
        print(f"\n== {k}: {len(v)}")
        if k in ("sdk-aurora", "sdk-missing", "hsd", "libc", "sdl", "other"):
            for i in range(0, len(v), 6):
                print("   " + ", ".join(v[i:i + 6]))
        else:
            print("   " + ", ".join(v[:12]) + (" ..." if len(v) > 12 else ""))

    # Per-unit view: which units have the most unresolved decomp references
    print("\nper-unit unresolved decomp functions/data (top 15):")
    cnt = []
    for u, syms in per_unit_undef.items():
        c = len([s for s in syms if s in undef and re.match(r"^(fn_|lbl_)", s)])
        cnt.append((c, u))
    for c, u in sorted(cnt, reverse=True)[:15]:
        print(f"  {c:4d} {u}")

    out = build / "link_census.txt"
    with open(out, "w") as f:
        for k, v in cls.items():
            for s in v:
                f.write(f"{k}\t{s}\n")
    print(f"\nfull list: {out}")

    missing = sum(len(cls.get(k, [])) for k in ("decomp-fn", "decomp-data", "sdk-missing", "hsd", "other"))
    print("nothing missing" if missing == 0 else f"{missing} symbols missing")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
