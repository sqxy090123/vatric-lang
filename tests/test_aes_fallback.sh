#!/bin/sh
# Batch 45 phase D: AES-NI runtime fallback via cpu_has. aes_fallback.vatr
# computes the FIPS-197 AES-128 ciphertext both ways (software + AES-NI),
# asserts they agree, then selects the result through `if (cpu_has("aes")==1)
# {AES-NI} else {software}`. Returns 29 (ciphertext checksum) on native + C.
# The VM rejects the AES-NI intrinsic at compile time, so this guarded pattern
# only compiles on C/x86 (documented limitation: the VM path must be pure-scalar).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/aes_fallback.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "aes_fallback: native=$rn C=$rc (29 = both paths agree, AES-NI branch taken)"
[ "$rn" -eq 29 ] || fail "native fallback (rc=$rn)"
[ "$rc" -eq 29 ] || fail "C fallback (rc=$rc)"
echo "PASS: aes_fallback"
