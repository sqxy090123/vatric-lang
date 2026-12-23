#!/bin/sh
# Batch 117: stdlib/sha256 hardware auto-dispatch. sha256() selects SHA-NI when
# cpu_has("sha") is set and software otherwise; sha256_soft() forces software.
# Both must produce the FIPS 180-4 digests for empty/"abc"/1KB/64KB and agree
# (exit 57 = Python-hashlib checksum of the four; 238 = the two paths disagree).
# C/x86 only: the SHA-NI intrinsics make the file un-compilable on the VM by
# design (TECH_DEBT #14), so the VM software-only build is a separate concern.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/sha256_dispatch.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "sha256_dispatch: native=$rn C=$rc (57 = FIPS digests, 238 = paths disagree)"
[ "$rn" -eq 57 ] || fail "native != 57 (rc=$rn)"
[ "$rc" -eq 57 ] || fail "C != 57 (rc=$rc)"
echo "PASS: sha256_dispatch (SHA-NI + software paths agree, FIPS digests; auto-dispatch)"
