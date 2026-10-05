#!/usr/bin/env python3
"""Generate PC-compilable copies of the few decomp units that use CodeWarrior
PowerPC inline assembly or MSL internals.

The decomp sources are never edited. Each rule below is an exact text anchor
plus the replacement; a rule whose anchor is missing is an error, so a change
in the decomp that moves the code is noticed instead of silently ignored.

The same rules, read as diffs, are the small `#ifdef TARGET_PC` guards that a
decomp-side fix would need (see port/docs/spike-report.md).

Usage: gen_pc_sources.py <out_dir>
Writes <out_dir>/src/game/math.c and <out_dir>/src/sysdolphin/baselib/debug.c.
"""
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]


class Rule:
    def __init__(self, pattern, repl, flags=re.S):
        self.pattern = re.compile(pattern, flags)
        self.repl = repl


# ---------------------------------------------------------------------------
# src/game/math.c: fn_800A2598 transforms a vertex stream with paired-single
# asm blocks. The first block preloads the view matrix into f4..f9, the second
# does one vertex: out = view * (x, y, z, 1) with ps_madd/ps_sum0.
# ---------------------------------------------------------------------------
MATH_RULES = [
    Rule(
        r"    asm \{\n        psq_l f4, 0\(view\), 0, 0\n.*?psq_l f9, 40\(view\), 0, 0\n    \}\n",
        "    /* TARGET_PC: view matrix is read directly below (was psq_l f4..f9). */\n",
    ),
    Rule(
        r"            asm \{\n                psq_l f10, 0\(src\), 0, 0\n.*?psq_st f13, 8\(out\), 1, 0\n            \}\n",
        """            {
                /* TARGET_PC replacement of the paired-single block: out = view * (x, y, z, 1). */
                f32 vx = src->x;
                f32 vy = src->y;
                f32 vz = src->z;
                src += 1;
                out[0] = view[0][0] * vx + view[0][1] * vy + view[0][2] * vz + view[0][3];
                out[1] = view[1][0] * vx + view[1][1] * vy + view[1][2] * vz + view[1][3];
                out[2] = view[2][0] * vx + view[2][1] * vy + view[2][2] * vz + view[2][3];
            }
""",
    ),
    # `extern inline float sqrtf` only exists to reproduce two .rodata doubles
    # (see the comment above it); on the host the C library's sqrtf is used.
    Rule(r"extern inline float sqrtf\(float x\)", "static inline float port_unused_sqrtf(float x)"),
    # `double __frsqrte(double x);` is a CodeWarrior intrinsic declared by hand
    # here; port/src/compat.c provides a real function instead.
]

# ---------------------------------------------------------------------------
# src/sysdolphin/baselib/debug.c: HSD_DebugSaveContext is hand-written PPC asm
# (saves SPRs into a debug OSContext); HSD_LogInit hooks the MSL FILE struct of
# stdout (write_proc), which does not exist in a host C library. Both are
# debugging aids: no-ops on PC.
# ---------------------------------------------------------------------------
DEBUG_RULES = [
    Rule(r"static __io_proc logFunc;\n", "/* TARGET_PC: MSL stdout hook removed */\n"),
    Rule(
        r"asm void HSD_DebugSaveContext\(void\)\n\{.*?\n    // clang-format on\n\}\n",
        "void HSD_DebugSaveContext(void)\n{\n    /* TARGET_PC: PPC SPR save has no host equivalent */\n}\n",
    ),
    Rule(
        r"static int report_func\(__file_handle arg0, unsigned char\* arg1, size_t\* arg2,\n\s+__idle_proc arg3\)\n\{.*?\n\}\n",
        "",
    ),
    Rule(
        r"void HSD_LogInit\(void\)\n\{.*?\n\}\n",
        "void HSD_LogInit(void)\n{\n    /* TARGET_PC: stdout->write_proc redirection removed */\n}\n",
    ),
]

UNITS = {
    "src/game/math.c": MATH_RULES,
    "src/sysdolphin/baselib/debug.c": DEBUG_RULES,
}


def generate(out_dir: Path) -> list:
    written = []
    for rel, rules in UNITS.items():
        text = (REPO / rel).read_text(encoding="utf-8")
        for i, rule in enumerate(rules):
            new, n = rule.pattern.subn(rule.repl, text, count=1)
            if n != 1:
                raise SystemExit(f"{rel}: rule {i} ({rule.pattern.pattern[:50]!r}) found no anchor")
            text = new
        dst = out_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        # Keep file/line context for diagnostics.
        dst.write_text(f'#line 1 "{rel}"\n' + text, encoding="utf-8")
        written.append(dst)
    return written


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    for p in generate(Path(sys.argv[1])):
        print(p)
