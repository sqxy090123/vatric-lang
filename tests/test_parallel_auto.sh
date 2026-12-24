#!/bin/sh
# Batch 129 Task 1: cpu_count() builtin + parallel_for auto-thread selection.
#  - cpu_count() returns the online CPU count on C/x86 (>=1) and 1 on the VM.
#  - parallel_for(threads<1, ...) auto-selects cpu_count(); the parallel result
#    must equal a serial map (checksum match) on both native and C.
#  - with >=2 cores, auto must be strictly faster than serial (real threading).
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
fail(){ echo "FAIL: $*" >&2; exit 1; }

"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null || fail "mother build"
MOTHER="$WORK/mother"

# --- cpu_count() ---
printf 'i64 main(){ return cpu_count(); }\n' > "$WORK/cc.vatr"
VATR_TARGET=c VATR_IN="$WORK/cc.vatr" VATR_OUT="$WORK/cc.c" "$MOTHER" 2>/dev/null || fail "cpu_count C emit"
gcc -O2 -o "$WORK/cc" "$WORK/cc.c" 2>/dev/null || fail "cpu_count C build"
set +e; "$WORK/cc" >/dev/null 2>&1; ccn=$?; set -e
[ "$ccn" -ge 1 ] || fail "cpu_count() C = $ccn (<1)"
VATR_IN="$WORK/cc.vatr" VATR_OUT="$WORK/cc.vatbc" "$MOTHER" 2>/dev/null || fail "cpu_count VM emit"
set +e; "$VATRVM" "$WORK/cc.vatbc" >/dev/null 2>&1; vmcc=$?; set -e
[ "$vmcc" -eq 1 ] || fail "cpu_count() VM = $vmcc (expect 1)"

# --- parallel_for auto correctness (parallel == serial) ---
F="$SRC_ROOT/tests/fixtures/parallel_auto.vatr"
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/a.s" "$MOTHER" 2>/dev/null || fail "native emit"
as "$WORK/a.s" -o "$WORK/a.o" 2>/dev/null || fail "as"
gcc -no-pie -o "$WORK/a" "$WORK/a.o" 2>/dev/null || fail "native link"
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/a.c" "$MOTHER" 2>/dev/null || fail "C emit"
gcc -O2 -o "$WORK/ac" "$WORK/a.c" 2>/dev/null || fail "C build"
set +e
MODE=chk "$WORK/a" >/dev/null 2>&1; r1=$?
MODE=chk PAR_TH=1 "$WORK/a" >/dev/null 2>&1; r2=$?
MODE=chk "$WORK/ac" >/dev/null 2>&1; r3=$?
set -e
[ "$r1" -eq 0 ] || fail "native auto: parallel != serial ($r1)"
[ "$r2" -eq 0 ] || fail "native serial-1: parallel != serial ($r2)"
[ "$r3" -eq 0 ] || fail "C auto: parallel != serial ($r3)"

# --- timing: auto (cpu_count cores) vs serial (only meaningful on >=2 cores) ---
t0=$(date +%s%N); MODE=s "$WORK/a" >/dev/null 2>&1; t1=$(date +%s%N); ser=$(( (t1-t0)/1000000 ))
t0=$(date +%s%N); MODE=p "$WORK/a" >/dev/null 2>&1; t1=$(date +%s%N); par=$(( (t1-t0)/1000000 ))
echo "cpu_count: C=$ccn VM=1; timing serial=${ser}ms auto=${par}ms"
if [ "$ccn" -ge 2 ]; then
    [ "$par" -lt "$ser" ] || fail "auto (${par}ms) not faster than serial (${ser}ms) on $ccn cores"
fi
echo "PASS: cpu_count + parallel_for auto-threads (parallel==serial, native==C)"
