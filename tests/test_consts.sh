#!/bin/sh
# Top-level named constants (`const NAME = <expr>;`) regression test.
#
# The self-hosted compiler must accept top-level `const` and lower it to an
# inlined IntLit, so `consts.vatr` (A=30, B=12, loop to A then +B) exits 42 on
# the native, C and VM backends. The LLVM bootstrap seed only supports LOCAL
# `const` (`const var x = ...`), so this test uses the self-hosted compiler
# (mother built from main.vatr, then the native compiler) and skips the seed VM.
#
# The LLVM-built seed needs a larger stack to compile the self-hosted source.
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

F="$SRC_ROOT/tests/fixtures/consts.vatr"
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

echo "consts: C=$rc_c x86=$rc_n vm=$rc_v (expect 42)"
if [ "$rc_c" -ne 42 ] || [ "$rc_n" -ne 42 ] || [ "$rc_v" -ne 42 ]; then
    echo "FAIL: consts"
    exit 1
fi
echo "PASS: consts"
