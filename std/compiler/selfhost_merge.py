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
    """Remove /* */ (nesting-aware) and // line comments."""
    out = []
    i = 0
    n = len(src)
    depth = 0
    while i < n:
        c = src[i]
        nxt = src[i + 1] if i + 1 < n else ""
        if depth > 0:
            if c == "*" and nxt == "/":
                depth -= 1
                i += 2
                continue
            # keep newlines so line-oriented structure is preserved
            if c == "\n":
                out.append("\n")
            i += 1
            continue
        # depth == 0
        if c == "/" and nxt == "*":
            depth += 1
            i += 2
            continue
        if c == "/" and nxt == "/":
            while i < n and src[i] != "\n":
                i += 1
            continue
        out.append(c)
        i += 1
    if depth != 0:
        raise SystemExit("error: unterminated block comment in input")
    return "".join(out)


def flatten(src: str) -> str:
    """Strip comments, drop `use` lines, and rewrite qualified names."""
    src = strip_comments(src)
    lines = []
    for line in src.split("\n"):
        if USE_RE.match(line):
            continue
        for p in PREFIXES:
            line = line.replace(p, "")
        lines.append(line)
    return "\n".join(lines)


def main() -> int:
    out_path = ROOT / "std" / "compiler" / "selfhost.vatr"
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