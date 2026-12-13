#!/bin/sh
# Local array literal initialisation (`[T; N] name = { ... };`) regression test.
#
# The self-hosted compiler must lower an array initialiser to per-element stores
# on the native, C and VM backends, and the elements must read back correctly.
# array_lit.vatr sums four SHA-256 K constants: (& 0xFF) = 157.
#
# Uses the self-hosted compiler (mother from main.vatr, then native); the LLVM
# seed does not implement array literal initialisers.
ulimit -s 65536 2>/dev/null || true
set -eu

SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

VATRICC="$1"   # C seed compiler (build/vatricc)
VATRVM="$2"    # VM interpreter (build/vatrvm)

"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother"
MOTHER="$WORK/mother"
VATR_TARGET=x86 VATR_IN="$SRC_ROOT/std/compiler/selfhost.vatr" VATR_OUT="$WORK/sh.s" "$MOTHER"
as -o "$WORK/sh.o" "$WORK/sh.s"
gcc -no-pie -o "$WORK/native" "$WORK/sh.o"
NATIVE="$WORK/native"

F="$SRC_ROOT/tests/fixtures/array_lit.vatr"
run_rc() {   # run_rc <cmd...>; echoes the exit code
    set +e
    "$@" >/dev/null 2>&1
    rc=$?
    set -e
    echo "$rc"
}

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$NATIVE"
gcc -O2 -o "$WORK/c" "$WORK/c.c"
rc_c=$(run_rc "$WORK/c")

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$NATIVE"
as -o "$WORK/n.o" "$WORK/n.s"
gcc -no-pie -o "$WORK/n" "$WORK/n.o"
rc_n=$(run_rc "$WORK/n")

VATR_IN="$F" VATR_OUT="$WORK/v.vatbc" "$NATIVE"
rc_v=$(run_rc "$VATRVM" "$WORK/v.vatbc")

echo "array_lit: C=$rc_c x86=$rc_n vm=$rc_v (expect 157)"
if [ "$rc_c" -ne 157 ] || [ "$rc_n" -ne 157 ] || [ "$rc_v" -ne 157 ]; then
    echo "FAIL: array_lit"
    exit 1
fi
echo "PASS: array_lit"
