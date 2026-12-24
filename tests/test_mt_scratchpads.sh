#!/bin/sh
# Batch 129 Task 4: parallel_for_tid + per-thread scratchpad pointer array.
#  - examples/mt_scratchpads.vatr: N=cpu_count() threads, each owns a 2 MiB
#    i64 scratchpad reached via i64** pads; parallel_for_tid hands each worker
#    its tid + its own pad. The aggregate checksum is scheduling-independent.
#  - native and C must exit 0 (parallel == serial in-process) and print the
#    SAME "threads=<n> agg=<v>"; two native runs must be byte-identical.
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
fail(){ echo "FAIL: $*" >&2; exit 1; }

"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null || fail "mother build"
MOTHER="$WORK/mother"
F="$SRC_ROOT/examples/mt_scratchpads.vatr"
rc(){ set +e; "$@" >/dev/null 2>&1; r=$?; set -e; echo "$r"; }

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/s.s" "$MOTHER" 2>/dev/null || fail "native emit"
as "$WORK/s.s" -o "$WORK/s.o" 2>/dev/null || fail "as"
gcc -no-pie -o "$WORK/sx" "$WORK/s.o" 2>/dev/null || fail "native link"
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/s.c" "$MOTHER" 2>/dev/null || fail "C emit"
gcc -O2 -o "$WORK/sc" "$WORK/s.c" 2>/dev/null || fail "C build"

[ "$(rc "$WORK/sx")" -eq 0 ] || fail "native: parallel aggregate != serial"
[ "$(rc "$WORK/sc")" -eq 0 ] || fail "C: parallel aggregate != serial"
o1=$("$WORK/sx" || true); o2=$("$WORK/sx" || true); oc=$("$WORK/sc" || true)
[ "$o1" = "$o2" ] || fail "native not deterministic: '$o1' vs '$o2'"
[ "$o1" = "$oc" ] || fail "native != C: '$o1' vs '$oc'"
echo "native/C: $o1"
echo "PASS: per-thread scratchpads (parallel==serial, native==C, deterministic)"
