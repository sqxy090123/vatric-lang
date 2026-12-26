#!/bin/sh
# Batch 138 (ra-unified): IR/RA path handles if/else. The accumulator and the
# VATR_RA=1 (IR + linear-scan RA) builds must both compute f(10)=70, and the
# RA asm must contain the IR emitter's `<func>_ir<id>` labels (proves the new
# if lowering is actually exercised, not a silent fallback).
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
fail(){ echo "FAIL: $*" >&2; exit 1; }
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null || fail "mother build"
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/ir_if.vatr"
rc(){ set +e; "$@" >/dev/null 2>&1; r=$?; set -e; echo "$r"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/a.s" "$MOTHER" 2>/dev/null || fail "acc emit"
as "$WORK/a.s" -o "$WORK/a.o" 2>/dev/null; gcc -no-pie -o "$WORK/a" "$WORK/a.o" 2>/dev/null || fail "acc link"
VATR_TARGET=x86 VATR_RA=1 VATR_IN="$F" VATR_OUT="$WORK/r.s" "$MOTHER" 2>/dev/null || fail "RA emit"
as "$WORK/r.s" -o "$WORK/r.o" 2>/dev/null; gcc -no-pie -o "$WORK/r" "$WORK/r.o" 2>/dev/null || fail "RA link"
a=$(rc "$WORK/a"); r=$(rc "$WORK/r")
[ "$a" = "70" ] || fail "accumulator=$a (expect 70)"
[ "$r" = "70" ] || fail "RA=$r (expect 70)"
grep -q '_ir' "$WORK/r.s" || fail "RA build did not use the IR emitter (no _ir labels)"
echo "PASS: IR/RA if/else (acc==RA==70, IR emitter exercised)"
