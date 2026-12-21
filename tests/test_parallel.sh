#!/bin/sh
# Batch 80: parallel_for (stdlib/parallel.vatr, pthreads). 4 threads each map a
# disjoint half of a 1000-element array; checksum must match the serial result
# (999000). Runs on native+C; the VM backend rejects fn values.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/parallel_demo.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "parallel_for: native=$rn C=$rc (expect 0)"
[ "$rn" -eq 0 ] || fail "native != 0 ($rn)"
[ "$rc" -eq 0 ] || fail "C != 0 ($rc)"
# Batch 96: fn values now compile on the VM (CALL_INDIRECT); the VM still does
# not run pthreads, so the VM path is not executed here.
set +e
VATR_IN="$F" VATR_OUT="$WORK/vm.vatbc" "$MOTHER" >"$WORK/vm.out" 2>&1; vrc=$?
set -e
[ "$vrc" -eq 0 ] || fail "VM compile failed (fn values should now compile on the VM)"
echo "PASS: parallel_for checksum (native==C; VM compiles fn ptr)"
