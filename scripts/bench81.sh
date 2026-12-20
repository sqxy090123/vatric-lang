#!/bin/sh
# Batch 81: parallel_for scaling benchmark. Prints serial vs p1/p2/p4/p8
# wall-clock (median of 5) for N in {10000,100000,1000000}. Build with -O3.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${TMPDIR:-/tmp}/bench81.$$"; mkdir -p "$WORK"
"$ROOT/build/vatricc" "$ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
VATR_TARGET=x86 VATR_IN="$ROOT/tests/bench81/bench.vatr" VATR_OUT="$WORK/b.s" "$WORK/mother" 2>/dev/null
as "$WORK/b.s" -o "$WORK/b.o" 2>/dev/null; gcc -O3 -no-pie -o "$WORK/b" "$WORK/b.o"
med(){ a=""; k=0; while [ $k -lt 5 ]; do s=$(date +%s%N); "$@" >/dev/null 2>&1 || true; e=$(date +%s%N); a="$a $(( (e-s)/1000000 ))"; k=$((k+1)); done; echo $a | tr ' ' '\n' | sort -n | sed -n 3p; }
for n in 10000 100000 1000000; do
  s=$(med "$WORK/b" s 1 $n); p1=$(med "$WORK/b" p 1 $n); p2=$(med "$WORK/b" p 2 $n)
  p4=$(med "$WORK/b" p 4 $n); p8=$(med "$WORK/b" p 8 $n)
  echo "N=$n serial=${s}ms p1=${p1}ms p2=${p2}ms($(awk "BEGIN{printf \"%.2f\",$s/$p2}")x) p4=${p4}ms($(awk "BEGIN{printf \"%.2f\",$s/$p4}")x) p8=${p8}ms($(awk "BEGIN{printf \"%.2f\",$s/$p8}")x)"
done
