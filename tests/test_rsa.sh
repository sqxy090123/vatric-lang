#!/bin/sh
# RSA-style 2048-bit modpow regression (multiplication + carry chains).
#
# rsa_bench.vatr computes m^65537 mod n for a fixed 2048-bit odd modulus using
# schoolbook 64x64->128 multiplication (Batch 56: umulhi/umullo intrinsics) and
# restoring binary long-division reduction. Native and C Vatric backends AND the
# standalone naive C reference (tests/rsa_ref.c) must agree on the checksum (exit
# code 31), matching Python pow(m, 65537, n) & 0xFF. The VM backend rejects the
# 128-bit multiply intrinsics at compile time. Native wall-clock is printed.
#
# Uses the self-hosted compiler (mother from main.vatr, then native).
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

F="$SRC_ROOT/examples/rsa_bench.vatr"
run_rc() {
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
t0=$(date +%s%N)
rc_n=$(run_rc "$WORK/n")
t1=$(date +%s%N)

# Batch 56: rsa_bench now uses umulhi/umullo (64x64->128), which the VM backend
# rejects (8-byte scalar slots). Expect a clean compile-time rejection.
set +e
VATR_IN="$F" VATR_OUT="$WORK/v.vbc" "$NATIVE" >/dev/null 2>&1
rc_v=$?
set -e

gcc -O2 -o "$WORK/ref" "$SRC_ROOT/tests/rsa_ref.c"
rc_r=$(run_rc "$WORK/ref")

echo "rsa_bench: native=$rc_n C=$rc_c ref=$rc_r (expect 31); VM compile rc=$rc_v (expect nonzero); native time=$(( (t1-t0)/1000000 ))ms"
if [ "$rc_n" -ne 31 ] || [ "$rc_c" -ne 31 ] || [ "$rc_r" -ne 31 ]; then
    echo "FAIL: rsa_bench"
    exit 1
fi
if [ "$rc_v" -eq 0 ]; then
    echo "FAIL: rsa_bench (VM did not reject umulhi/umullo)"
    exit 1
fi
echo "PASS: rsa_bench"
