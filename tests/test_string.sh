#!/bin/sh
# Batch 67: string ops over SliceByte (stdlib/string.vatr). Built on `use`
# inclusion (string.vatr transitively uses slice.vatr). KAT: eq/find/cmp/
# starts_with/concat; native, C and (if present) VM must all return 14.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/string.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "string: native=$rn C=$rc (14 = 1+0+2-1-1+1+1+11, &0xFF)"
[ "$rn" -eq 14 ] || fail "native string KAT != 14 (rc=$rn)"
[ "$rc" -eq 14 ] || fail "C string KAT != 14 (rc=$rc)"

if [ -x "$SRC_ROOT/build/vatrvm" ]; then
    VATR_IN="$F" VATR_OUT="$WORK/s.vatbc" "$MOTHER" 2>/dev/null
    rv=$(run_rc "$SRC_ROOT/build/vatrvm" "$WORK/s.vatbc")
    echo "string VM=$rv"
    [ "$rv" -eq 14 ] || fail "VM string KAT != 14 (rc=$rv)"
fi
echo "PASS: string (native==C==14)"
