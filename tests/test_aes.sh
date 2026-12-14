#!/bin/sh
# AES-128 regression (pure Vatric, FIPS-197 Appendix B vector).
# aes.vatr encrypts 00112233445566778899aabbccddeeff under key 000102..0f and
# returns the checksum of the ciphertext (sum of 16 bytes & 0xFF = 29, matching
# Python/FIPS-197 69c4e0d86a7b0430d8cdb78070b4c55a). All three backends agree.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother"
MOTHER="$WORK/mother"
VATR_TARGET=x86 VATR_IN="$SRC_ROOT/std/compiler/selfhost.vatr" VATR_OUT="$WORK/sh.s" "$MOTHER"
as -o "$WORK/sh.o" "$WORK/sh.s"; gcc -no-pie -o "$WORK/native" "$WORK/sh.o"; NATIVE="$WORK/native"
F="$SRC_ROOT/tests/fixtures/aes.vatr"
run_rc() { set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$NATIVE"; gcc -O2 -o "$WORK/c" "$WORK/c.c"; rc_c=$(run_rc "$WORK/c")
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$NATIVE"; as -o "$WORK/n.o" "$WORK/n.s"; gcc -no-pie -o "$WORK/n" "$WORK/n.o"; rc_n=$(run_rc "$WORK/n")
VATR_IN="$F" VATR_OUT="$WORK/v.vatbc" "$NATIVE"; rc_v=$(run_rc "$VATRVM" "$WORK/v.vatbc")
echo "aes: C=$rc_c x86=$rc_n vm=$rc_v (expect 29)"
if [ "$rc_c" -ne 29 ] || [ "$rc_n" -ne 29 ] || [ "$rc_v" -ne 29 ]; then echo "FAIL: aes"; exit 1; fi
echo "PASS: aes"
