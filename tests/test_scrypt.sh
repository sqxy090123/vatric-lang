#!/bin/sh
# Batch 106: pure-Vatric scrypt (PBKDF2-HMAC-SHA256 + Salsa20/8 + scryptBlockMix
# + scryptROMix). Validates the RFC 7914 section 12 vector
#   scrypt(P="", S="", N=16, r=1, p=1, dkLen=64), whose first byte is 0x77 = 119,
# on all three backends (C, x86-64, VM). The VM handles this small-memory case.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
F="$SRC_ROOT/examples/scrypt.vatr"

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/s.c" "$MOTHER" 2>/dev/null
gcc -O2 -w -o "$WORK/sc" "$WORK/s.c" 2>/dev/null
rc=$(run_rc "$WORK/sc")

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/s.s" "$MOTHER" 2>/dev/null
as "$WORK/s.s" -o "$WORK/s.o" 2>/dev/null
gcc -O2 -no-pie -o "$WORK/sx" "$WORK/s.o" 2>/dev/null
rx=$(run_rc "$WORK/sx")

VATR_IN="$F" VATR_OUT="$WORK/s.vatbc" "$MOTHER" 2>/dev/null
rvn=$(run_rc "$VATRVM" "$WORK/s.vatbc")

echo "scrypt RFC7914: C=$rc x86=$rx vm=$rvn (expect 119 each)"
[ "$rc" -eq 119 ] || fail "C != 119 ($rc)"
[ "$rx" -eq 119 ] || fail "x86 != 119 ($rx)"
[ "$rvn" -eq 119 ] || fail "VM != 119 ($rvn)"
echo "PASS: scrypt matches RFC 7914 on C/x86/VM"
