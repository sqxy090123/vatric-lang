#!/bin/sh
# Batch 108 (TECH_DEBT #16): guard the portable idiom for non-byte scalar heap
# arrays. native/VM use 8-byte slots for u32, C packs 4 -- so size the array
# `count * 8` (correct everywhere; C over-allocates harmlessly). Fixture sums
# (3*i+1) for i in 0..99 = 14950 -> exit 102. Verified on C, x86-64 and VM.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
F="$SRC_ROOT/tests/fixtures/u32_slot.vatr"

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/u.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/uc" "$WORK/u.c" 2>/dev/null
rc=$(run_rc "$WORK/uc")

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/u.s" "$MOTHER" 2>/dev/null
as "$WORK/u.s" -o "$WORK/u.o" 2>/dev/null
gcc -no-pie -o "$WORK/ux" "$WORK/u.o" 2>/dev/null
rx=$(run_rc "$WORK/ux")

VATR_IN="$F" VATR_OUT="$WORK/u.vatbc" "$MOTHER" 2>/dev/null
rvn=$(run_rc "$VATRVM" "$WORK/u.vatbc")

echo "u32_slot (malloc(n*8)): C=$rc x86=$rx vm=$rvn (expect 102 each)"
[ "$rc" -eq 102 ] || fail "C != 102 ($rc)"
[ "$rx" -eq 102 ] || fail "x86 != 102 ($rx)"
[ "$rvn" -eq 102 ] || fail "VM != 102 ($rvn)"
echo "PASS: portable u32 heap-array idiom (count*8) is correct on C/x86/VM"
