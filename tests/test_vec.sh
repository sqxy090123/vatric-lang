#!/bin/sh
# Batch 68: growable VecInt/VecByte (stdlib/vec.vatr). push 100 into a cap-2
# VecInt (doubles repeatedly), sum, as_slice, pop; VecByte as a string buffer.
# native, C and (if present) VM must all return 57.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/vec.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "vec: native=$rn C=$rc (57 = 4950+99+99+98+97+97+26+2015, &0xFF)"
[ "$rn" -eq 57 ] || fail "native vec KAT != 57 (rc=$rn)"
[ "$rc" -eq 57 ] || fail "C vec KAT != 57 (rc=$rc)"

if [ -x "$SRC_ROOT/build/vatrvm" ]; then
    VATR_IN="$F" VATR_OUT="$WORK/s.vatbc" "$MOTHER" 2>/dev/null
    rv=$(run_rc "$SRC_ROOT/build/vatrvm" "$WORK/s.vatbc")
    echo "vec VM=$rv"
    [ "$rv" -eq 57 ] || fail "VM vec KAT != 57 (rc=$rv)"
fi
echo "PASS: vec (native==C==57)"
