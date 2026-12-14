#!/bin/sh
# BLAKE2b-256 compression regression (pure Vatric).
#
# blake2b.vatr computes BLAKE2b-256("abc") and BLAKE2b-256("") and returns
# 115 ^ 157 = 238 (each checksum = sum of the 32 digest bytes & 0xFF, matching
# Python hashlib.blake2b(digest_size=32)). All three backends must agree.
#
# Uses the self-hosted compiler (mother from main.vatr, then native); the LLVM
# bootstrap seed does not parse top-level array globals / array literals here.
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

F="$SRC_ROOT/tests/fixtures/blake2b.vatr"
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

echo "blake2b: C=$rc_c x86=$rc_n vm=$rc_v (expect 238)"
if [ "$rc_c" -ne 238 ] || [ "$rc_n" -ne 238 ] || [ "$rc_v" -ne 238 ]; then
    echo "FAIL: blake2b"
    exit 1
fi
echo "PASS: blake2b"
