#!/bin/sh
# Batch 34 S1 v4 SIMD verification (pure Vatric, C + native x86 backends).
# blake2b_g_v4.vatr runs a 2-way SSE2 G function (v4 type + vadd4/vxor4/vrotr4/
# vload16/vstore16) against a scalar G on two packed lanes and asserts the
# results are bit-identical. Exit 0 = mismatch sentinel; a nonzero checksum =
# all lanes matched. This script requires:
#   - C and x86 backends agree (same nonzero exit), proving both SIMD lowerings
#     (GCC vector extension vs SSE2) are bit-for-bit identical, and
#   - the scalar and v4 G functions agree (nonzero rules out the 0 sentinel).
# The VM backend has no v4 lowering and rejects these intrinsics by design, so
# it is not exercised here.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother"
MOTHER="$WORK/mother"
VATR_TARGET=x86 VATR_IN="$SRC_ROOT/std/compiler/selfhost.vatr" VATR_OUT="$WORK/sh.s" "$MOTHER"
as -o "$WORK/sh.o" "$WORK/sh.s"; gcc -no-pie -o "$WORK/native" "$WORK/sh.o"; NATIVE="$WORK/native"
F="$SRC_ROOT/tests/fixtures/blake2b_g_v4.vatr"
run_rc() { set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$NATIVE"; gcc -O2 -o "$WORK/c" "$WORK/c.c"; rc_c=$(run_rc "$WORK/c")
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$NATIVE"; as -o "$WORK/n.o" "$WORK/n.s"; gcc -no-pie -o "$WORK/n" "$WORK/n.o"; rc_n=$(run_rc "$WORK/n")
echo "v4: C=$rc_c x86=$rc_n (nonzero = scalar==v4 on both)"
if [ "$rc_c" -eq 0 ] || [ "$rc_n" -eq 0 ]; then echo "FAIL: v4/scalar mismatch (0 sentinel)"; exit 1; fi
if [ "$rc_c" -ne "$rc_n" ]; then echo "FAIL: v4 C and x86 disagree ($rc_c vs $rc_n)"; exit 1; fi
echo "PASS: v4"
