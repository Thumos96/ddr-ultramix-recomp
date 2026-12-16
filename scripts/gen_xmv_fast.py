#!/usr/bin/env python3
"""Build-time: register-cached copies of the movie decoder's hot leaves.

    py -3 scripts/gen_xmv_fast.py <src/recomp/gen> <output .c>

CMake runs this after the lift (CMakeLists.txt); the output goes to the build
directory and is never committed, like the lifted code it is made from.

Lifted code keeps every guest register in a global -- the general-purpose
ones in the CPU structure, the MMX ones thread-local (recomp_types_simd.h) --
so each emulated instruction loads and stores memory and the compiler cannot
keep a value in a host register. For a SIMD loop that is most of its cost:
DDR Ultramix's XMV picture conversion ran ~40x faster native.

The functions listed here are leaves: no calls, no indirect jumps, one
return. Each gets a copy, sub_X_fast, whose body is the lifted sub_X_gen's,
statement for statement, with the registers in locals: loaded from the
globals at entry, written back at the return. The guest sees the same
registers and memory either way; only where they are kept between two
instructions differs. recomp_manual.c chooses the copy (RECOMP_XMV_FAST=0 for
the lifted one). A function that is not a leaf any more after a re-lift is
refused here rather than copied.
"""

import re
import sys
from pathlib import Path

FUNCS = [
    "000D6DF2",   # 8x8 inverse DCT
    "000D7AFE",   # loop filter
    "000D7CCC",   # loop filter
    "000D88CC",
    "000D86CD",
    "000D7A79",
]
GPRS = ["eax", "ecx", "edx", "ebx", "esi", "edi", "esp"]
MMX = [f"mm{i}" for i in range(8)]
XMM = [f"xmm{i}" for i in range(8)]


def find(gen_dir, name):
    head = f"void sub_{name}_gen(void)"
    for path in sorted(Path(gen_dir).glob("*.c")):
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        for i, line in enumerate(lines):
            if line.strip() == head:
                for j in range(i + 1, len(lines)):
                    if lines[j] == "}":
                        return lines[i + 1:j + 1]       # "{" .. "}"
                break
    return None


def main():
    gen_dir, out = sys.argv[1], sys.argv[2]
    parts = [
        "/* Generated at build time by scripts/gen_xmv_fast.py from the lifted",
        " * code in src/recomp/gen. Not committed. See that script. */",
        "#define RECOMP_GENERATED_CODE",
        '#include "recomp_funcs.h"',
        "#include <math.h>",
        "",
    ]
    made = 0
    for name in FUNCS:
        body = find(gen_dir, name)
        if body is None:
            sys.exit(f"gen_xmv_fast: sub_{name}_gen not found in {gen_dir} "
                     "(is it wrapped in recomp_manual.c, and the lift current?)")
        text = "\n".join(body)
        if re.search(r"\bsub_[0-9A-F]{8}\w*\s*\(|RECOMP_ICALL|recomp_dispatch|ICALL_", text):
            sys.exit(f"gen_xmv_fast: sub_{name}_gen calls something; not a leaf, not copied")
        if text.count("return;") != 1:
            sys.exit(f"gen_xmv_fast: sub_{name}_gen has {text.count('return;')} returns")
        uses_xmm = re.search(r"\bxmm[0-7]\b", text) is not None
        # A lift with recompose's register cache (tools/recomp/regcache.py)
        # already keeps the registers it names in locals (`#define eax
        # _rc_eax`) and stores them before its return; only the others are
        # cached here, or the store below would overwrite its result.
        regs = [r for r in GPRS + MMX + (XMM if uses_xmm else [])
                if f"#define {r} _rc_{r}" not in text]
        load = []
        store = []
        for reg in regs:
            typ = "uint32_t" if reg in GPRS else ("RecompMmx" if reg in MMX else "RecompXmm")
            load.append(f"    {typ} l_{reg} = g_{reg};")
            store.append(f"    g_{reg} = l_{reg};")
        inner = body[1:-1]                                   # without "{" and "}"
        inner = [l.replace("return;", "goto fast_exit;") for l in inner]
        parts.append("")
        for reg in regs:
            parts.append(f"#undef {reg}")
            parts.append(f"#define {reg} l_{reg}")
        parts.append(f"void sub_{name}_fast(void)")
        parts.append("{")
        parts.extend(load)
        parts.append("    {")
        parts.extend(inner)
        parts.append("    }")
        parts.append("fast_exit: ;")
        parts.extend(store)
        parts.append("}")
        for reg in regs:
            parts.append(f"#undef {reg}")
            parts.append(f"#define {reg} g_{reg}")
        made += 1
    Path(out).write_text("\n".join(parts) + "\n", encoding="utf-8")
    print(f"gen_xmv_fast: {made} function(s) -> {out}")


if __name__ == "__main__":
    main()
