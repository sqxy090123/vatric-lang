#!/bin/sh
# Batch 56: umulhi/umullo intrinsics (full 64x64->128 unsigned multiply).
# umul.vatr checks the high/low halves against a Python-bigint reference for
# several products (incl. a carry into the high half) and returns 0 only when
# every half matches. Requires:
#   - native x86 and C backends both return 0 (bit-identical 128-bit product),
#   - native emits a real `mul`/`imul` (no 4x 32-bit assembly), and
#   - the VM backend REJECTS the intrinsics at compile time (nonzero exit).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/umul.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "umul: native=$rn C=$rc (0 = all 64x64->128 halves match bigint reference)"
[ "$rn" -eq 0 ] || fail "native umulhi/umullo mismatch (rc=$rn)"
[ "$rc" -eq 0 ] || fail "C umulhi/umullo mismatch (rc=$rc)"
grep -q "mul rcx" "$WORK/n.s" || fail "native did not emit 'mul rcx' for umulhi"
set +e; VATR_TARGET=vm VATR_IN="$F" VATR_OUT="$WORK/x.vbc" "$MOTHER" >/dev/null 2>&1; rv=$?; set -e
[ "$rv" -ne 0 ] || fail "VM did not reject umulhi/umullo"
echo "PASS: umul (native==C==bigint, emits mul rcx, VM rejects)"
