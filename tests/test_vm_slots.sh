#!/bin/sh
# Batch 94 (#8): the VM addresses >255 local slots (version-2 u16 slot operand).
# C-seed VM does not support local arrays, so the VM path here is mother->vatbc
# (the shipped self-hosted VM codegen).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
F="$SRC_ROOT/tests/fixtures/slots_u16.vatr"

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/f.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/fc" "$WORK/f.c" 2>/dev/null
rc=$(run_rc "$WORK/fc")

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/f.s" "$MOTHER" 2>/dev/null
as "$WORK/f.s" -o "$WORK/f.o" 2>/dev/null
gcc -no-pie -o "$WORK/fx" "$WORK/f.o" 2>/dev/null
rx=$(run_rc "$WORK/fx")

VATR_IN="$F" VATR_OUT="$WORK/f.vatbc" "$MOTHER" 2>/dev/null
rv=$(run_rc "$VATRVM" "$WORK/f.vatbc")

echo "slots_u16: C=$rc x86=$rx vm=$rv (expect 106)"
[ "$rc" -eq 106 ] || fail "C != 106 ($rc)"
[ "$rx" -eq 106 ] || fail "x86 != 106 ($rx)"
[ "$rv" -eq 106 ] || fail "vm != 106 ($rv)"
echo "PASS: VM addresses >255 local slots (u16)"
