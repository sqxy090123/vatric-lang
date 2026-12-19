#!/bin/sh
# Batch 48 task 1: paddd / palignr / sha256msg1 / sha256msg2 intrinsics.
# vec48.vatr checks paddd + palignr against scalar references and exercises
# msg1/msg2; returns 0 on success. Native and C must both return 0; the VM
# rejects these v4 intrinsics by design.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/vec48.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "vec48: native=$rn C=$rc (0 = paddd/palignr match scalar, msg1/msg2 run)"
[ "$rn" -eq 0 ] || fail "native vec48 (rc=$rn)"
[ "$rc" -eq 0 ] || fail "C vec48 (rc=$rc)"
set +e; VATR_TARGET=vm VATR_IN="$F" VATR_OUT="$WORK/x.vbc" "$MOTHER" >/dev/null 2>&1; rv=$?; set -e
[ "$rv" -ne 0 ] || fail "VM did not reject v4 intrinsics"
echo "PASS: vec48"
