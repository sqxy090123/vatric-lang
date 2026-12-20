#!/bin/sh
# Batch 75: stdlib/args.vatr (native+C; VM has no argv).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/args.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
set +e; "$WORK/n" --verbose --threads=4 first_arg >/dev/null 2>&1; rn=$?; set -e
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
set +e; "$WORK/c" --verbose --threads=4 first_arg >/dev/null 2>&1; rc=$?; set -e
echo "args: native=$rn C=$rc (expect 161)"
[ "$rn" -eq 161 ] || fail "native != 161 ($rn)"
[ "$rc" -eq 161 ] || fail "C != 161 ($rc)"
echo "PASS: args (native==C)"
