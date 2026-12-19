#!/bin/sh
# Batch 47 task 1: SHA-NI (sha256rnds2). sha_ni.vatr compresses the SHA-256("abc")
# block via software SHA-256 and via SHA-NI sha256rnds2 (scalar message schedule),
# and returns 191 (low byte of the digest 0xba7816bf) only when both equal the
# published hash; other codes are distinct failures. Native + C must both pass;
# the VM rejects the intrinsic by design.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/sha_ni.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "sha_ni: native=$rn C=$rc (191 = SHA-256(abc) == software)"
[ "$rn" -eq 191 ] || fail "native SHA-NI != SHA-256(abc) (rc=$rn)"
[ "$rc" -eq 191 ] || fail "C SHA-NI != SHA-256(abc) (rc=$rc)"
set +e; VATR_TARGET=vm VATR_IN="$F" VATR_OUT="$WORK/x.vbc" "$MOTHER" >/dev/null 2>&1; rv=$?; set -e
[ "$rv" -ne 0 ] || fail "VM did not reject SHA-NI"
echo "PASS: sha_ni"
