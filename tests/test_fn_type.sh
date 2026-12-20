#!/bin/sh
# Batch 77 T1: fn-pointer type declarations (param/local/return) parse+compile.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/fn_type_decl.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "fn_type: native=$rn C=$rc (expect 7)"
[ "$rn" -eq 7 ] || fail "native != 7 ($rn)"
[ "$rc" -eq 7 ] || fail "C != 7 ($rc)"
if [ -x "$SRC_ROOT/build/vatrvm" ]; then
    VATR_IN="$F" VATR_OUT="$WORK/s.vatbc" "$MOTHER" 2>/dev/null
    rv=$(run_rc "$SRC_ROOT/build/vatrvm" "$WORK/s.vatbc"); echo "fn_type VM=$rv"
    [ "$rv" -eq 7 ] || fail "VM != 7 ($rv)"
fi
echo "PASS: fn_type declarations (native==C==VM==7)"
