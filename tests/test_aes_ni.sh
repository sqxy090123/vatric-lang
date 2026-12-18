#!/bin/sh
# Batch 45 phase B: AES-NI intrinsics (aesenc/aesenclast/aeskeygenassist).
# aes_ni.vatr encrypts the FIPS-197 AES-128 vector three ways -- software AES,
# AES-NI (v4), and the published known answer -- and returns 29 (sum of the 16
# ciphertext bytes) only when all three agree; other codes are distinct failures
# (200 software, 201 AES-NI, 202 SW!=NI, 203 aeskeygenassist). Requires:
#   - native x86 and C backends both return 29 (bit-identical AES-NI), and
#   - the VM backend REJECTS the intrinsics at compile time (nonzero exit).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/aes_ni.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "aes_ni: native=$rn C=$rc (29 = FIPS-197 ciphertext checksum)"
[ "$rn" -eq 29 ] || fail "native AES-NI != FIPS-197 (rc=$rn)"
[ "$rc" -eq 29 ] || fail "C AES-NI != FIPS-197 (rc=$rc)"
set +e; VATR_TARGET=vm VATR_IN="$F" VATR_OUT="$WORK/x.vbc" "$MOTHER" >/dev/null 2>&1; rv=$?; set -e
[ "$rv" -ne 0 ] || fail "VM did not reject AES-NI intrinsics"
echo "PASS: aes_ni (native==C==FIPS-197, VM rejects)"
