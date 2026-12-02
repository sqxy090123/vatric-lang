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