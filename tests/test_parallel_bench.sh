#!/bin/sh
# Batch 81: parallel_for correctness under CPU-bound load. serial and parallel
# must produce identical checksums (catches the r10 loop-promotion bug: a
# member-call inside a promoted loop clobbered the counter). Also prints timing.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/bench81/bench.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
rc(){ set +e; timeout 60 "$@" >/dev/null 2>&1; r=$?; set -e; echo "$r"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -O3 -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
for n in 1000 20000; do
    s=$(rc "$WORK/n" s 1 "$n"); p2=$(rc "$WORK/n" p 2 "$n"); p4=$(rc "$WORK/n" p 4 "$n")
    echo "n=$n serial=$s parallel2=$p2 parallel4=$p4"
    [ "$s" -eq "$p2" ] || fail "checksum mismatch serial vs p2 (n=$n: $s vs $p2)"
    [ "$s" -eq "$p4" ] || fail "checksum mismatch serial vs p4 (n=$n: $s vs $p4)"
done
echo "PASS: parallel_for checksum == serial (CPU-bound)"
