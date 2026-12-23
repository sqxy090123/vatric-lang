#!/bin/sh
# Batch 118: mixed "mining" benchmark. C -O3 (tests/mixed_c.c) and Vatric native
# opt3 (tests/mixed_vatric.vatr: randomx-like + SHA-256 + BLAKE2b + AES + 4 MiB
# scratchpad) must produce identical 16-hex checksums for two seeds at K=256, and
# the two seeds must differ (parameter-dependent). Vatric-only (the stdlib SHA-NI
# intrinsics make it un-compilable on the VM).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
fail(){ echo "FAIL: $*" >&2; exit 1; }
gcc -O3 -w -o "$WORK/rc" "$SRC_ROOT/tests/mixed_c.c" 2>/dev/null || fail "gcc C reference failed"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
VATR_TARGET=x86 VATR_OPT=3 VATR_IN="$SRC_ROOT/tests/mixed_vatric.vatr" VATR_OUT="$WORK/v.s" "$WORK/mother" 2>/dev/null
as "$WORK/v.s" -o "$WORK/v.o" 2>/dev/null || fail "as failed"
gcc -no-pie -o "$WORK/v" "$WORK/v.o" 2>/dev/null || fail "link failed"
ca=""; cb=""
for seed in 0xdead 0xabcd; do
  c=$("$WORK/rc" "$seed" 256 || true)
  v=$("$WORK/v" "$seed" 256 || true)
  [ "$c" = "$v" ] || fail "seed=$seed C($c) != Vatric($v)"
  if [ "$seed" = "0xdead" ]; then ca=$c; else cb=$c; fi
  echo "seed=$seed checksum=$c (C==Vatric)"
done
[ "$ca" != "$cb" ] || fail "two seeds produced identical checksums (not parameter-dependent)"
echo "PASS: mixed C==Vatric for 2 seeds (K=256); seeds differ"
