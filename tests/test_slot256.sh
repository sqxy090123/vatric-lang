#!/bin/sh
# >255 local slots (u16 LOAD/STORE/ADDR) regression.
#
# slot256.vatr declares a local [i64;256] array (slots 0..255) followed by
# locals at slots 256+, which the old u8 slot operand truncated (aliasing array
# elements). All four checks must pass, so the program exits 4 on native, C, VM.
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

F="$SRC_ROOT/tests/fixtures/slot256.vatr"
run_rc() { set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$NATIVE"
gcc -O2 -o "$WORK/c" "$WORK/c.c"
rc_c=$(run_rc "$WORK/c")

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$NATIVE"
as -o "$WORK/n.o" "$WORK/n.s"
gcc -no-pie -o "$WORK/n" "$WORK/n.o"
rc_n=$(run_rc "$WORK/n")

VATR_IN="$F" VATR_OUT="$WORK/v.vatbc" "$NATIVE"
rc_v=$(run_rc "$VATRVM" "$WORK/v.vatbc")

echo "slot256: C=$rc_c x86=$rc_n vm=$rc_v (expect 4)"
if [ "$rc_c" -ne 4 ] || [ "$rc_n" -ne 4 ] || [ "$rc_v" -ne 4 ]; then
    echo "FAIL: slot256"
    exit 1
fi
echo "PASS: slot256"
