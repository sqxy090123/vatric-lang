#!/bin/sh
# Batch 79: && / || short-circuit (rhs not evaluated) and yield strict 0/1.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/shortcircuit_effects.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
VATR_IN="$F" VATR_OUT="$WORK/s.vatbc" "$MOTHER" 2>/dev/null
rv=$(run_rc "$SRC_ROOT/build/vatrvm" "$WORK/s.vatbc")
echo "shortcircuit: native=$rn C=$rc VM=$rv (expect 0)"
[ "$rn" -eq 0 ] || fail "native != 0 ($rn)"
[ "$rc" -eq 0 ] || fail "C != 0 ($rc)"
[ "$rv" -eq 0 ] || fail "VM != 0 ($rv)"
echo "PASS: &&/|| short-circuit + 0/1 normalization (native==C==VM==0)"
