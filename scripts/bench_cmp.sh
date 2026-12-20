#!/bin/sh
# Batch 81 Task 3: fair comparison -- C (-O3, pthread) vs Vatric (x86, gcc -O3),
# same software SHA-256d mining. Prints serial and 2-thread wall-clock + ratio.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
W="${TMPDIR:-/tmp}/cmp81.$$"; mkdir -p "$W"
"$ROOT/build/vatricc" "$ROOT/std/compiler/main.vatr" -o "$W/mother" 2>/dev/null
VATR_TARGET=x86 VATR_IN="$ROOT/examples/parallel_sha256d.vatr" VATR_OUT="$W/v.s" "$W/mother" 2>/dev/null
as "$W/v.s" -o "$W/v.o" 2>/dev/null; gcc -O3 -pthread -no-pie -o "$W/v" "$W/v.o"
gcc -O3 -pthread -o "$W/c" "$ROOT/examples/parallel_sha256d.c"
med(){ a=""; k=0; while [ $k -lt 5 ]; do s=$(date +%s%N); "$@" >/dev/null 2>&1 || true; e=$(date +%s%N); a="$a $(( (e-s)/1000000 ))"; k=$((k+1)); done; echo $a | tr ' ' '\n' | sort -n | sed -n 3p; }
N=200000
vs=$(med "$W/v" s 1 $N); vp=$(med "$W/v" p 2 $N)
cs=$(med "$W/c" s 1 $N); cp=$(med "$W/c" p 2 $N)
echo "N=$N SHA-256d (software), median of 5:"
echo "  C      -O3: serial=${cs}ms  p2=${cp}ms"
echo "  Vatric x86: serial=${vs}ms  p2=${vp}ms"
echo "  ratio (Vatric/C, p2): $(awk "BEGIN{printf \"%.2f\",$vp/$cp}")x"
