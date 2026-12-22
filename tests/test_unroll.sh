#!/bin/sh
# Batch 105: `#unroll(N)` expands a while loop into N guarded, block-wrapped
# copies. The guarded form must be equivalent to the plain loop for a divisible
# trip count, a remainder, `break`, and `continue` (fixture -> 119).
#
# The feature lives in the self-hosted compiler, so it is exercised through the
# mother build on all three of its backends (C, x86-64, VM). The C bootstrap
# seed (build/vatricc) predates #unroll and must reject it with a clean error
# rather than emit wrong code -- asserted here too.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
F="$SRC_ROOT/tests/fixtures/unroll.vatr"

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/f.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/fc" "$WORK/f.c" 2>/dev/null
rc=$(run_rc "$WORK/fc")

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/f.s" "$MOTHER" 2>/dev/null
as "$WORK/f.s" -o "$WORK/f.o" 2>/dev/null
gcc -no-pie -o "$WORK/fx" "$WORK/f.o" 2>/dev/null
rx=$(run_rc "$WORK/fx")

VATR_IN="$F" VATR_OUT="$WORK/f.vatbc" "$MOTHER" 2>/dev/null
rvn=$(run_rc "$VATRVM" "$WORK/f.vatbc")

# C bootstrap seed must reject #unroll (nonzero), not miscompile it.
rseed=$(run_rc "$VATRICC" "$F" --backend=vm -o "$WORK/seed.vatbc")

echo "unroll: C=$rc x86=$rx vm-native=$rvn cseed-rc=$rseed (expect 119/119/119, seed!=0)"
[ "$rc" -eq 119 ] || fail "C != 119 ($rc)"
[ "$rx" -eq 119 ] || fail "x86 != 119 ($rx)"
[ "$rvn" -eq 119 ] || fail "vm-native != 119 ($rvn)"
[ "$rseed" -ne 0 ] || fail "C seed unexpectedly accepted #unroll"
echo "PASS: #unroll(N) is correct on C/x86/VM; C seed cleanly rejects it"
