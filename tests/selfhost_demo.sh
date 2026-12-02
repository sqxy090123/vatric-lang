#!/bin/sh
# Self-hosting subset demo (task 16, step 1) -- end-to-end regression test.
#
# Proves the pure-Vatric compiler (std/lexer + std/parser + std/codegen, built
# into the mother compiler `vatc_vatr` by the C vatricc) compiles a real,
# non-trivial program and the result runs correctly on the VM.
#
# Pipeline:
#   C vatricc  -> vatc_vatr                       (the Vatric-written compiler)
#   vatc_vatr  -> selfhost_demo.vatr -> demo.vatbc (compile a real program)
#   vatrvm     -> demo.vatbc                       (run it; expect exit 202)
set -eu

SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

VATRICC="$1"
VATRVM="$2"

# 1) Build the mother compiler (Vatric compiler compiled by the C vatricc).
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/vatc_vatr"

# 2) Use it to compile the demo program to bytecode.
VATR_IN="$SRC_ROOT/tests/fixtures/selfhost_demo.vatr" \
VATR_OUT="$WORK/demo.vatbc" \
"$WORK/vatc_vatr"

# 3) Run the demo on the VM; it must exit 202.
set +e
"$VATRVM" "$WORK/demo.vatbc"
rc=$?
set -e

if [ "$rc" -ne 202 ]; then
    echo "selfhost_demo: expected exit 202, got $rc" >&2
    exit 1
fi
echo "selfhost_demo: OK (vatc_vatr compiled selfhost_demo.vatr, vatrvm exit 202)"

# 4) Pointer/heap layer (task 16 step 2): ADDR/DEREF/STOREF through vatc_vatr.
VATR_IN="$SRC_ROOT/tests/fixtures/selfhost_ptr.vatr" \
VATR_OUT="$WORK/ptr.vatbc" \
"$WORK/vatc_vatr"

set +e
"$VATRVM" "$WORK/ptr.vatbc"
prc=$?
set -e

if [ "$prc" -ne 7 ]; then
    echo "selfhost_ptr: expected exit 7, got $prc" >&2
    exit 1
fi
echo "selfhost_ptr: OK (ADDR/DEREF/STOREF pointer layer, vatrvm exit 7)"

# 5) Struct + member access + malloc (task 16 step 2b).
VATR_IN="$SRC_ROOT/tests/fixtures/selfhost_struct.vatr" \
VATR_OUT="$WORK/struct.vatbc" \
"$WORK/vatc_vatr"

set +e
"$VATRVM" "$WORK/struct.vatbc"
src=$?
set -e

if [ "$src" -ne 7 ]; then
    echo "selfhost_struct: expected exit 7, got $src" >&2
    exit 1
fi
echo "selfhost_struct: OK (struct + member access + malloc, vatrvm exit 7)"