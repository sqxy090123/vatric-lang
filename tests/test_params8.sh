#!/bin/sh
# >6-argument SysV stack passing regression.
#
# params8.vatr defines a recursive 8-parameter function: the 7th/8th args are
# passed on the stack and read back at [rbp+16]/[rbp+24]. The result must be
# 203 on the native, C and VM backends (the native backend previously dropped
# args beyond the 6th).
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

F="$SRC_ROOT/tests/fixtures/params8.vatr"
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

echo "params8: C=$rc_c x86=$rc_n vm=$rc_v (expect 203)"
if [ "$rc_c" -ne 203 ] || [ "$rc_n" -ne 203 ] || [ "$rc_v" -ne 203 ]; then
    echo "FAIL: params8"
    exit 1
fi
echo "PASS: params8"

# Run a fixture through all three backends and assert a common exit code.
check3() {   # check3 <fixture-name> <expected-rc>
    local lab="$1" exp="$2"
    local f="$SRC_ROOT/tests/fixtures/$lab.vatr"
    VATR_TARGET=c   VATR_IN="$f" VATR_OUT="$WORK/${lab}.c" "$NATIVE"
    gcc -O2 -o "$WORK/${lab}_c" "$WORK/${lab}.c"
    local c=$(run_rc "$WORK/${lab}_c")
    VATR_TARGET=x86 VATR_IN="$f" VATR_OUT="$WORK/${lab}.s" "$NATIVE"
    as -o "$WORK/${lab}.o" "$WORK/${lab}.s"
    gcc -no-pie -o "$WORK/${lab}_n" "$WORK/${lab}.o"
    local n=$(run_rc "$WORK/${lab}_n")
    VATR_IN="$f" VATR_OUT="$WORK/${lab}.vatbc" "$NATIVE"
    local v=$(run_rc "$VATRVM" "$WORK/${lab}.vatbc")
    echo "$lab: C=$c x86=$n vm=$v (expect $exp)"
    if [ "$c" -ne "$exp" ] || [ "$n" -ne "$exp" ] || [ "$v" -ne "$exp" ]; then
        echo "FAIL: $lab (C/x86/vm disagree)"
        exit 1
    fi
    echo "PASS: $lab"
}

# sret6: a >6-arg call that ALSO returns a >16-byte struct. The 16-byte
# alignment pad must sit BELOW the stack arguments (the callee reads stack arg k
# at rsp_at_call + 8k), so the first stack arg stays at the rsp value at the
# `call`. Before that fix the native binary read the pad as its first stack arg.
check3 sret6 18

# struct_byval: by-value struct return, by-value struct parameter, whole-struct
# assignment, and a nested struct-returning call -- all three backends must
# agree (the VM backend previously returned only the first field).
check3 struct_byval 92
