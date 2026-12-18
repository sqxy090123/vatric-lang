#!/bin/bash
# Batch 42: C vs Vatric cross-language benchmark for three workload types
# (mem = memory-bound, cpu = CPU-bound, mix = mixed). Seeds are passed at
# runtime via VATR_S1/S2/S3 (both sides read them with getenv+strtoul) so no
# optimizer can constant-fold. Each program's checksum (& 0xFF) is its exit
# code and MUST be identical across C -O0/-O2/-O3 and Vatric opt0/opt3.
#
# Usage: run.sh [full|check] [vatricc-path]
#   full  : timing matrix, median of 9 runs (default)
#   check : one run each, assert checksum consistency only (fast; used by CTest)
set -u
MODE="${1:-full}"
VATRICC="${2:-build/vatricc}"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
export VATR_S1=0x12345678 VATR_S2=0x9abcdef0 VATR_S3=0x0f1e2d3c
ulimit -s 65536 2>/dev/null || true

"$VATRICC" "$ROOT/std/compiler/main.vatr" -o "$W/mother" >/dev/null 2>&1 || { echo "mother build FAILED"; exit 1; }
MB="$W/mother"

median9(){ local xs=() i t0 t1; for i in 1 2 3 4 5 6 7 8 9; do t0=$(date +%s%N); "$@" >/dev/null 2>&1; t1=$(date +%s%N); xs+=($(( (t1-t0)/1000 ))); done; printf '%s\n' "${xs[@]}" | sort -n | sed -n '5p'; }
build_v(){ # src opt out
  VATR_OPT="$2" VATR_TARGET=x86 VATR_IN="$1" VATR_OUT="$W/t.s" "$MB" >/dev/null 2>&1
  as "$W/t.s" -o "$W/t.o" 2>/dev/null; gcc -no-pie -o "$3" "$W/t.o" 2>/dev/null; }

printf '%-5s %9s %9s %9s %9s %9s   checksums\n' algo C-O0 C-O2 C-O3 Vopt0 Vopt3
fail=0
for a in mem cpu mix; do
  SRC="$ROOT/tests/bench42/$a"
  gcc -O0 -o "$W/$a.c0" "$SRC.c" 2>/dev/null
  gcc -O2 -o "$W/$a.c2" "$SRC.c" 2>/dev/null
  gcc -O3 -o "$W/$a.c3" "$SRC.c" 2>/dev/null
  build_v "$SRC.vatr" 0 "$W/$a.v0"
  build_v "$SRC.vatr" 3 "$W/$a.v3"
  "$W/$a.c0" >/dev/null 2>&1; r0=$?
  "$W/$a.c2" >/dev/null 2>&1; r2=$?
  "$W/$a.c3" >/dev/null 2>&1; r3=$?
  "$W/$a.v0" >/dev/null 2>&1; v0=$?
  "$W/$a.v3" >/dev/null 2>&1; v3=$?
  chk="$r0"
  [ "$r2" = "$chk" ] || fail=1
  [ "$r3" = "$chk" ] || fail=1
  [ "$v0" = "$chk" ] || fail=1
  [ "$v3" = "$chk" ] || fail=1
  if [ "$MODE" = full ]; then
    t0=$(median9 "$W/$a.c0"); t2=$(median9 "$W/$a.c2"); t3=$(median9 "$W/$a.c3")
    tv0=$(median9 "$W/$a.v0"); tv3=$(median9 "$W/$a.v3")
    printf '%-5s %7sus %7sus %7sus %7sus %7sus   C0=%s C2=%s C3=%s V0=%s V3=%s\n' "$a" "$t0" "$t2" "$t3" "$tv0" "$tv3" "$r0" "$r2" "$r3" "$v0" "$v3"
  else
    printf '%-5s   checksums C0=%s C2=%s C3=%s V0=%s V3=%s\n' "$a" "$r0" "$r2" "$r3" "$v0" "$v3"
  fi
done
if [ "$fail" = 1 ]; then echo "FAIL: checksum mismatch across backends/opt levels"; exit 1; fi
echo "PASS: all checksums consistent"
