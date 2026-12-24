#!/bin/sh
# Batch 129 Task 3: stdlib/mutex.vatr spinlock (atomic_cas/atomic_xchg).
#  - mutex_counter: 2 threads each lock -> non-atomic ctr++ -> unlock; with
#    correct mutual exclusion the final counter is exactly 2*50000 (exit 0).
#    Verified on native and C.
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
fail(){ echo "FAIL: $*" >&2; exit 1; }

"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null || fail "mother build"
MOTHER="$WORK/mother"
F="$SRC_ROOT/tests/fixtures/mutex_counter.vatr"
rc(){ set +e; "$@" >/dev/null 2>&1; r=$?; set -e; echo "$r"; }

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/m.s" "$MOTHER" 2>/dev/null || fail "native emit"
as "$WORK/m.s" -o "$WORK/m.o" 2>/dev/null || fail "as"
gcc -no-pie -o "$WORK/mx" "$WORK/m.o" 2>/dev/null || fail "native link"
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/m.c" "$MOTHER" 2>/dev/null || fail "C emit"
gcc -O2 -o "$WORK/mc" "$WORK/m.c" 2>/dev/null || fail "C build"

[ "$(rc "$WORK/mx")" -eq 0 ] || fail "mutex mutual exclusion native: lost update"
[ "$(rc "$WORK/mc")" -eq 0 ] || fail "mutex mutual exclusion C: lost update"
echo "PASS: mutex lock/unlock mutual exclusion (native==C, exact count)"
