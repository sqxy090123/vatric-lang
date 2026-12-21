#!/bin/sh
# Batch 79: member call syntax `o.field(args)` (indirect call of a fn field),
# incl. a nested member chain and a 2-arg fn. C, x86 and (Batch 96) the VM all
# run and agree.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
VATRVM="${2:-$SRC_ROOT/build/vatrvm}"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/fn_member_call.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
VATR_IN="$F" VATR_OUT="$WORK/vm.vatbc" "$MOTHER" 2>/dev/null
rv=$(run_rc "$VATRVM" "$WORK/vm.vatbc")
echo "member_call: native=$rn C=$rc VM=$rv (expect 15)"
[ "$rn" -eq 15 ] || fail "native != 15 ($rn)"
[ "$rc" -eq 15 ] || fail "C != 15 ($rc)"
[ "$rv" -eq 15 ] || fail "VM != 15 ($rv)"
echo "PASS: member calls (native==C==VM==15)"
