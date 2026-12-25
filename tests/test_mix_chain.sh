#!/bin/sh
# Batch 134: chained RandomX-like mixed benchmark (SHA-256 / BLAKE2b-256 /
# RSA-256 modexp per random block, output re-SHA-256'd, 2^15 steps). The C
# reference (tests/mix_chain_c.c, -O3) and the Vatric program (tests/mix_chain.vatr,
# C backend + native x86) must produce identical 16-hex checksums for seeds
# 0x0000 and 0xdead, and the two seeds must differ. K=1024 here for speed; the
# full 2^15 run is what the benchmark reports. Vatric-only (stdlib SHA-NI v4
# intrinsics + RSA umulhi make it un-compilable on the VM).
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
fail(){ echo "FAIL: $*" >&2; exit 1; }
K=1024
gcc -O3 -o "$WORK/rc" "$SRC_ROOT/tests/mix_chain_c.c" 2>/dev/null || fail "gcc C reference failed"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null || fail "mother build"
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/mix_chain.vatr"
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/v.c" "$MOTHER" 2>/dev/null || fail "Vatric C-backend emit"
gcc -O2 -o "$WORK/vc" "$WORK/v.c" 2>/dev/null || fail "Vatric C-backend build"
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/v.s" "$MOTHER" 2>/dev/null || fail "Vatric x86 emit"
as "$WORK/v.s" -o "$WORK/v.o" 2>/dev/null || fail "as"
gcc -no-pie -o "$WORK/vx" "$WORK/v.o" 2>/dev/null || fail "Vatric x86 link"
ca=""; cb=""
for seed in 0x0000 0xdead; do
  c=$("$WORK/rc" "$seed" $K || true)
  vc=$("$WORK/vc" "$seed" $K || true)
  vx=$("$WORK/vx" "$seed" $K || true)
  [ "$c" = "$vc" ] || fail "seed=$seed C($c) != VatricC($vc)"
  [ "$c" = "$vx" ] || fail "seed=$seed C($c) != VatricX86($vx)"
  if [ "$seed" = 0x0000 ]; then ca=$c; else cb=$c; fi
  echo "seed=$seed checksum=$c (C==VatricC==VatricX86)"
done
[ "$ca" != "$cb" ] || fail "two seeds produced identical checksums (not parameter-dependent)"
echo "PASS: mix_chain C==Vatric for 2 seeds (K=$K); seeds differ"
