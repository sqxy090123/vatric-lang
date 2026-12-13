#!/bin/sh
# Global variables regression test (.data / .bss).
#
# A global scalar counter (initialized) and a global array (zero-initialized)
# are mutated in one function and read in another. globals.vatr must exit 48 on
# the native, C and VM backends -- proving the three agree on global storage.
#
# Uses the self-hosted compiler (mother from main.vatr, then native); the LLVM
# bootstrap seed does not parse top-level array globals.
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

F="$SRC_ROOT/tests/fixtures/globals.vatr"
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

echo "globals: C=$rc_c x86=$rc_n vm=$rc_v (expect 48)"
if [ "$rc_c" -ne 48 ] || [ "$rc_n" -ne 48 ] || [ "$rc_v" -ne 48 ]; then
    echo "FAIL: globals"
    exit 1
fi
echo "PASS: globals"
