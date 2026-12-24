#!/bin/sh
# Batch 129 Task 2: atomic_add / atomic_cas / atomic_xchg builtins.
#  - single-thread semantics (atomic_sem): returns 138 on native and C.
#  - race-freedom (atomic_counter): 2 threads x 100000 atomic_adds -> exactly
#    200000 (no lost update) -> exit 0 on native and C.
#  - the VM must reject atomics (compile error, no output).
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
fail(){ echo "FAIL: $*" >&2; exit 1; }

"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null || fail "mother build"
MOTHER="$WORK/mother"

build2(){ # $1=src, $2=tag -> builds $WORK/$2x (native) and $WORK/$2c (C)
    VATR_TARGET=x86 VATR_IN="$1" VATR_OUT="$WORK/$2.s" "$MOTHER" 2>/dev/null || fail "$2 native emit"
    as "$WORK/$2.s" -o "$WORK/$2.o" 2>/dev/null || fail "$2 as"
    gcc -no-pie -o "$WORK/$2x" "$WORK/$2.o" 2>/dev/null || fail "$2 native link"
    VATR_TARGET=c VATR_IN="$1" VATR_OUT="$WORK/$2.c" "$MOTHER" 2>/dev/null || fail "$2 C emit"
    gcc -O2 -o "$WORK/$2c" "$WORK/$2.c" 2>/dev/null || fail "$2 C build"
}
rc(){ set +e; "$@" >/dev/null 2>&1; r=$?; set -e; echo "$r"; }

# --- single-thread semantics ---
SEM="$SRC_ROOT/tests/fixtures/atomic_sem.vatr"
build2 "$SEM" sem
[ "$(rc "$WORK/semx")" -eq 138 ] || fail "atomic semantics native != 138"
[ "$(rc "$WORK/semc")" -eq 138 ] || fail "atomic semantics C != 138"

# --- race-freedom ---
RACE="$SRC_ROOT/tests/fixtures/atomic_counter.vatr"
build2 "$RACE" race
[ "$(rc "$WORK/racex")" -eq 0 ] || fail "atomic race native: lost update"
[ "$(rc "$WORK/racec")" -eq 0 ] || fail "atomic race C: lost update"

# --- VM reject ---
set +e
VATR_IN="$SEM" VATR_OUT="$WORK/sem.vatbc" "$MOTHER" >"$WORK/vm.txt" 2>&1; vrc=$?
set -e
[ "$vrc" -ne 0 ] || fail "VM did not reject atomics (rc=$vrc)"
[ ! -f "$WORK/sem.vatbc" ] || fail "VM produced output for atomics"
echo "PASS: atomics semantics=138, race-free (native==C), VM rejects"
