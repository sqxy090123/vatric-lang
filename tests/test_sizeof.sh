#!/bin/sh
# Batch 40 phase B: sizeof (C + native x86 + VM).
# Builds the product compiler (mother) from source, then checks sizeof_generic.vatr
# exits 42 on C, native x86 and the VM. Covers sizeof(type), sizeof(struct
# instance), sizeof(variable), generic sizeof(T) folded per instantiation, and
# sizeof(T) inside a generic alloc<T> body.
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
run_rc() { set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
fail() { echo "FAIL: $*" >&2; exit 1; }

F="$SRC_ROOT/tests/fixtures/sizeof_generic.vatr"
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/sz.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/sz.c.bin" "$WORK/sz.c" 2>/dev/null
rc_c=$(run_rc "$WORK/sz.c.bin")
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/sz.s" "$MOTHER" 2>/dev/null
as -o "$WORK/sz.o" "$WORK/sz.s" 2>/dev/null
gcc -no-pie -o "$WORK/sz.x" "$WORK/sz.o" 2>/dev/null
rc_x=$(run_rc "$WORK/sz.x")
VATR_IN="$F" VATR_OUT="$WORK/sz.vatbc" "$MOTHER" 2>/dev/null
rc_v=$(run_rc "$VATRVM" "$WORK/sz.vatbc")

[ "$rc_c" = "42" ] || fail "sizeof C exit $rc_c (want 42)"
[ "$rc_x" = "42" ] || fail "sizeof x86 exit $rc_x (want 42)"
[ "$rc_v" = "42" ] || fail "sizeof VM exit $rc_v (want 42)"
echo "PASS: sizeof C=$rc_c x86=$rc_x VM=$rc_v"
echo "PASS: sizeof"
