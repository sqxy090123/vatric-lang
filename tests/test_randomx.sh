#!/bin/sh
# Batch 112: RandomX-like random-instruction-set benchmark. The C reference
# (tests/randomx_c.c, gcc -O3) and the Vatric program (tests/randomx_vatric.vatr,
# C backend + x86-64) must produce identical 64-bit checksums AND identical
# first-10-instruction dumps for two seeds; the two seeds must give different
# checksums (proves the result is parameter-dependent). Seeds are passed on the
# command line (never hard-coded in source).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
fail(){ echo "FAIL: $*" >&2; exit 1; }

gcc -O3 -o "$WORK/rc" "$SRC_ROOT/tests/randomx_c.c" 2>/dev/null || fail "gcc C reference failed"

"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
F="$SRC_ROOT/tests/randomx_vatric.vatr"

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/v.c" "$MOTHER" 2>/dev/null
gcc -O3 -w -o "$WORK/vc" "$WORK/v.c" 2>/dev/null || fail "Vatric C-backend build failed"
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/v.s" "$MOTHER" 2>/dev/null
as "$WORK/v.s" -o "$WORK/v.o" 2>/dev/null
gcc -no-pie -o "$WORK/vx" "$WORK/v.o" 2>/dev/null || fail "Vatric x86 build failed"

ca=""; cb=""
for seed in alpha beta; do
  c=$("$WORK/rc" "$seed" 1024 || true)
  vc=$("$WORK/vc" "$seed" 1024 || true)
  vx=$("$WORK/vx" "$seed" 1024 || true)
  [ "$c" = "$vc" ] || fail "seed=$seed checksum C($c) != VatricC($vc)"
  [ "$c" = "$vx" ] || fail "seed=$seed checksum C($c) != VatricX86($vx)"
  # dump: first 10 instruction words must be byte-identical
  "$WORK/rc" "$seed" 1024 dump | head -10 > "$WORK/dc.txt"
  "$WORK/vx" "$seed" 1024 dump | head -10 > "$WORK/dv.txt"
  diff -q "$WORK/dc.txt" "$WORK/dv.txt" >/dev/null || fail "seed=$seed dump mismatch"
  if [ "$seed" = alpha ]; then ca=$c; else cb=$c; fi
  echo "seed=$seed checksum=$c (C==VatricC==VatricX86, dump match)"
done
[ "$ca" != "$cb" ] || fail "two seeds produced identical checksums (not parameter-dependent)"
echo "PASS: RandomX-like VM matches C for 2 seeds (checksum + dump); seeds differ"
