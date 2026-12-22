#!/usr/bin/env python3
"""Merge the pure-Vatric compiler modules into a single self-hosting source.

Task 16 (true self-hosting). The Vatric compiler written in Vatric currently
compiles a single translation unit (a set of top-level functions); it has no
module system yet. To feed the compiler its own source, we therefore flatten
the modular pipeline into one `use`-free .vatr file:

    memory.vatr + lexer.vatr + ast.vatr + parser.vatr + codegen.vatr + cemit.vatr + main.vatr
        -> std/compiler/selfhost.vatr

Each input is processed by:
  1. stripping comments (nesting-aware block comments + line comments), and
  2. removing `use "<path>" as <name>;` statements, and
  3. rewriting qualified names (mem::, lx::, ast::, ps::, cg::) to the flat
     global symbols they resolve to after the merge.

A cross-module symbol survey (functions, structs, enums) shows the six modules
already use disjoint names, so no alias/rename is required today. When Vatric
gains a real module system, the flattening (and the name collisions it would
eventually cause) can be replaced by proper name mangling.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent  # repo root (std/compiler -> ../..)

# Concatenation order = dependency order.
MODULES = [
    ("stdlib/memory.vatr", "memory"),
    ("std/lexer/lexer.vatr", "lexer"),
    ("std/parser/ast.vatr", "ast"),
    ("std/parser/parser.vatr", "parser"),
    ("std/codegen/codegen.vatr", "codegen"),
    ("std/cemit/cemit.vatr", "cemit"),
    ("std/backend/ir.vatr", "ir"),
    ("std/backend/x86_64.vatr", "backend"),
    ("std/compiler/main.vatr", "driver"),
]

# Qualified-name prefixes to flatten (namespace alias -> nothing).
PREFIXES = ["mem::", "lx::", "ast::", "ps::", "cg::", "ce::", "x86::", "ir::"]

USE_RE = re.compile(r'^\s*use\s+"[^"]*"\s+as\s+\w+\s*;\s*$')


def strip_comments(src: str) -> str:
    """Remove /* */ (nesting-aware) and // line comments.

    Batch 102: jump between comment markers with str.find (C speed) instead of
    iterating character by character -- byte-identical output, ~10x faster.
    Newlines inside comments are preserved so line-oriented structure survives.
    """
    out = []
    i = 0
    n = len(src)
    depth = 0
    while i < n:
        if depth > 0:
            a = src.find("/*", i)
            b = src.find("*/", i)
            if b < 0:
                raise SystemExit("error: unterminated block comment in input")
            if a >= 0 and a < b:
                out.append("\n" * src.count("\n", i, a))
                depth += 1
                i = a + 2
            else:
                out.append("\n" * src.count("\n", i, b))
                depth -= 1
                i = b + 2
            continue
        a = src.find("/*", i)
        b = src.find("//", i)
        if a < 0 and b < 0:
            out.append(src[i:])
            break
        if a >= 0 and (b < 0 or a < b):
            out.append(src[i:a])
            depth = 1
            i = a + 2
            continue
        # line comment at b: drop to end of line, keep the newline for next pass
        out.append(src[i:b])
        j = src.find("\n", b)
        i = n if j < 0 else j
    return "".join(out)


def flatten(src: str) -> str:
    """Strip comments, drop `use` lines, and rewrite qualified names."""
    src = strip_comments(src)
    lines = [ln for ln in src.split("\n") if not USE_RE.match(ln)]
    src = "\n".join(lines)
    for p in PREFIXES:  # 8 whole-string passes (not 8 per line)
        src = src.replace(p, "")
    return src


def _up_to_date(out_path) -> bool:
    """Batch 102: skip the merge when no input module is newer than the output
    (the common `dev_relay step` no-op case). Self-hosted on mtimes -- editing
    any module bumps its mtime above the existing selfhost.vatr."""
    if not out_path.exists():
        return False
    out_mtime = out_path.stat().st_mtime
    for rel, _ in MODULES:
        p = ROOT / rel
        if not p.exists() or p.stat().st_mtime > out_mtime:
            return False
    return True


def main() -> int:
    out_path = ROOT / "std" / "compiler" / "selfhost.vatr"
    if _up_to_date(out_path):
        print(f"up to date: {out_path.relative_to(ROOT)} (skipped merge)")
        return 0
    header = (
        "/* std/compiler/selfhost.vatr -- AUTO-GENERATED, do not edit.\n"
        " *\n"
        " * Flattened single-file image of the pure-Vatric compiler pipeline\n"
        " * (memory + lexer + ast + parser + codegen + cemit + driver), produced by\n"
        " * std/compiler/selfhost_merge.py. This is the source that the Vatric\n"
        " * compiler compiles when it compiles itself (the self-hosting jump).\n"
        " */\n"
    )
    parts = [header]
    for rel, label in MODULES:
        path = ROOT / rel
        text = flatten(path.read_text())
        parts.append(f"\n/* ==== begin {label} ({rel}) ==== */\n{text}\n/* ==== end {label} ==== */\n")
    out_path.write_text("".join(parts))
    total = sum(len(p) for p in parts)
    print(f"wrote {out_path.relative_to(ROOT)} ({total} bytes, {len(MODULES)} modules)")
    return 0


if __name__ == "__main__":
    sys.exit(main())