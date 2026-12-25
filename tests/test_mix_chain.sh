#!/bin/sh
# Batch 134/135: chained RandomX-like mixed benchmark (SHA-256 / BLAKE2b-256 /
# RSA-256 modexp per random block, output re-SHA-256'd). The C reference
# (tests/mix_chain_c.c, -O3) and the Vatric program (tests/mix_chain.vatr,
# C backend + native x86) must produce identical checksums for seeds 0x0000 and
# 0xdead across all op-modes: r=random(sm%3), s=SHA, b=BLAKE2b, x=RSA,
# m=mining-mix(10% RSA), h=hash-only(no RSA). K=1024 here for speed.
# Vatric-only (stdlib SHA-NI v4 intrinsics + RSA umulhi -> no VM).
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
for mode in r s b x m h; do
  ca=""; cb=""
  for seed in 0x0000 0xdead; do
    c=$("$WORK/rc" "$seed" $K "$mode" || true)
    vc=$("$WORK/vc" "$seed" $K "$mode" || true)
    vx=$("$WORK/vx" "$seed" $K "$mode" || true)
    [ "$c" = "$vc" ] || fail "mode=$mode seed=$seed C($c) != VatricC($vc)"
    [ "$c" = "$vx" ] || fail "mode=$mode seed=$seed C($c) != VatricX86($vx)"
    if [ "$seed" = 0x0000 ]; then ca=$c; else cb=$c; fi
  done
  [ "$ca" != "$cb" ] || fail "mode=$mode: two seeds gave identical checksums"
  echo "mode=$mode ok ($ca / $cb)"
done
echo "PASS: mix_chain C==Vatric across modes r,s,b,x,m,h for 2 seeds (K=$K)"
