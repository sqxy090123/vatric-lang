#!/bin/sh
# Batch 54 task 3: AES residency boundary test. aes_loop_boundary.vatr runs
# aesenc on a v4 state inside a loop that also makes a real function call, so
# the residency tracker must DISABLE residency (xmm is caller-saved) and keep
# vs in memory -> native must equal C. Also exercises a candidate read after
# the loop (vstore16 writeback).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/aes_loop_boundary.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "aes_loop_boundary: native=$rn C=$rc (call-loop -> residency disabled; must match)"
[ "$rn" -eq "$rc" ] || fail "native ($rn) != C ($rc) -- residency corrupted a call-loop"
echo "PASS: aes_loop_boundary"
