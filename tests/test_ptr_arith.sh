#!/bin/sh
# Batch 92: pointer arithmetic scaling on the native x86-64 backend must match C
# for `p + i`, `i + p` (commutative) and `p - q` (element difference). Guards the
# `int + ptr` / `ptr - ptr` gaps fixed in Batch 92. (The VM backend's pointer
# scaling is a separate, still-open debt; this test is C vs x86 only.)
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }

F="$SRC_ROOT/tests/fixtures/ptr_arith.vatr"

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/f.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/fc" "$WORK/f.c" 2>/dev/null
rc=$(run_rc "$WORK/fc")

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/f.s" "$MOTHER" 2>/dev/null
as "$WORK/f.s" -o "$WORK/f.o" 2>/dev/null
gcc -no-pie -o "$WORK/fx" "$WORK/f.o" 2>/dev/null
rx=$(run_rc "$WORK/fx")

echo "ptr_arith: C=$rc x86=$rx (expect 94)"
[ "$rc" -eq 94 ] || fail "C != 94 ($rc)"
[ "$rx" -eq 94 ] || fail "x86 != 94 ($rx)"
echo "PASS: x86 pointer arithmetic (p+i, i+p, p-q) matches C"
