#!/bin/sh
# Batch 116: comparison-to-branch peephole. A comparison used as an if/while
# (or `&&` lhs) condition is emitted directly as `cmp; j<inverse-cc>` instead of
# materializing a 0/1 (`cmp; setcc al; movzx rax, al`) and re-testing it with
# `test rax, rax; jz`. This test proves the fusion FIRED (no setcc left in the
# emitted .text for the fixture's single loop condition, an inverse conditional
# jump present) AND is correct (native == C). Whole-suite correctness (C/x86/VM
# checksums) is covered by the other CTests; the bench shows the speedup.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/cmp_loop.vatr"
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "cmp_branch: native=$rn C=$rc (44 = sum(0..999)&255)"
[ "$rn" -eq 44 ] || fail "native != 44 (rc=$rn)"
[ "$rc" -eq 44 ] || fail "C != 44 (rc=$rc)"
[ "$rn" -eq "$rc" ] || fail "native != C ($rn vs $rc)"
# Effectiveness: the loop condition is fused -> no setcc materialization left.
nset=$(grep -cE 'set(e|ne|l|le|g|ge) al' "$WORK/n.s" 2>/dev/null || true)
[ "${nset:-0}" -eq 0 ] || fail "comparison not fused: $nset setcc left in .s"
grep -qE '^[[:space:]]+j(n?e|ge|le|l|g) \.L' "$WORK/n.s" || fail "no fused conditional jump in .s"
echo "PASS: cmp_branch (loop condition fused to j<cc>; native==C==44; no setcc)"
