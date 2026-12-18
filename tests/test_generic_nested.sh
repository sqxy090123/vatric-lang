#!/bin/sh
# Batch 41: nested generic structs (A<B<C>> with `>>` split from SHR) and a
# plain right-shift regression. generic_nested.vatr must exit 42 on the C,
# native x86 and VM backends (2-level + 3-level nested field access + `x >> 2`).
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
run_rc() { set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
fail() { echo "FAIL: $*" >&2; exit 1; }

F="$SRC_ROOT/tests/fixtures/generic_nested.vatr"
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/n.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/n.c.bin" "$WORK/n.c" 2>/dev/null
rc_c=$(run_rc "$WORK/n.c.bin")
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as -o "$WORK/n.o" "$WORK/n.s" 2>/dev/null
gcc -no-pie -o "$WORK/n.x" "$WORK/n.o" 2>/dev/null
rc_x=$(run_rc "$WORK/n.x")
VATR_IN="$F" VATR_OUT="$WORK/n.vatbc" "$MOTHER" 2>/dev/null
rc_v=$(run_rc "$VATRVM" "$WORK/n.vatbc")

[ "$rc_c" = "42" ] || fail "generic_nested C exit $rc_c (want 42)"
[ "$rc_x" = "42" ] || fail "generic_nested x86 exit $rc_x (want 42)"
[ "$rc_v" = "42" ] || fail "generic_nested VM exit $rc_v (want 42)"
echo "PASS: generic_nested C=$rc_c x86=$rc_x VM=$rc_v (nested + SHR)"
echo "PASS: generic_nested"
