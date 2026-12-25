#!/bin/sh
# Batch 133 (TECH_DEBT #17): unsigned `u64 /` and `u64 %` (high-bit-set dividend)
# must be unsigned on all three backends. Before the fix x86 (and the self-host
# VM) emitted a signed idiv, giving q=-1 for 0xFFFF..F0/12. The program folds
# high bytes of the quotients so the signed/unsigned difference is visible via
# the exit code; C, x86 and VM must each match a Python-computed unsigned value.
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
fail(){ echo "FAIL: $*" >&2; exit 1; }

expected=$(python3 -c '
a=(2**64-16); q=a//12; r=a%12
b=(2**64-100); q2=b//7; r2=b%7
h=((q>>56)^(q2>>56)^(r<<4)^(r2<<2)^((q>>40)&255))&255
print(h)')
echo "unsigned reference = $expected"

"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null || fail "mother build"
MOTHER="$WORK/mother"
F="$SRC_ROOT/tests/fixtures/u64_div.vatr"
rc(){ set +e; "$@" >/dev/null 2>&1; r=$?; set -e; echo "$r"; }

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null || fail "C emit"
gcc -O2 -o "$WORK/c" "$WORK/c.c" 2>/dev/null || fail "C build"
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/x.s" "$MOTHER" 2>/dev/null || fail "x86 emit"
as "$WORK/x.s" -o "$WORK/x.o" 2>/dev/null || fail "as"
gcc -no-pie -o "$WORK/x" "$WORK/x.o" 2>/dev/null || fail "x86 link"
VATR_IN="$F" VATR_OUT="$WORK/v.vatbc" "$MOTHER" 2>/dev/null || fail "VM emit"

c=$(rc "$WORK/c"); x=$(rc "$WORK/x"); v=$(rc "$VATRVM" "$WORK/v.vatbc")
echo "C=$c x86=$x VM=$v (expect $expected)"
[ "$c" = "$expected" ] || fail "C = $c != $expected"
[ "$x" = "$expected" ] || fail "x86 = $x != $expected (unsigned div)"
[ "$v" = "$expected" ] || fail "VM = $v != $expected (unsigned div)"
echo "PASS: u64 / and % are unsigned on C, x86 and VM"
