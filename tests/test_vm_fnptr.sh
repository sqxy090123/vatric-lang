#!/bin/sh
# Batch 96: VM indirect calls (fn values / CALL_INDIRECT) and argc/argv.
# - fn ptr: a fn-typed local and a struct fn field, called indirectly -> 22
# - argc: main(i64 argc, byte** argv) sees argc; run with 2 extra args -> 3
# Both must agree on C, x86 and VM.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }

# ---- fn ptr (no args) ----
F="$SRC_ROOT/tests/fixtures/vm_fnptr.vatr"
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/fp.c" "$MOTHER" 2>/dev/null; gcc -w -o "$WORK/fpc" "$WORK/fp.c" 2>/dev/null
rc=$(run_rc "$WORK/fpc")
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/fp.s" "$MOTHER" 2>/dev/null; as "$WORK/fp.s" -o "$WORK/fp.o" 2>/dev/null; gcc -no-pie -o "$WORK/fpx" "$WORK/fp.o" 2>/dev/null
rx=$(run_rc "$WORK/fpx")
VATR_IN="$F" VATR_OUT="$WORK/fp.vatbc" "$MOTHER" 2>/dev/null
rv=$(run_rc "$VATRVM" "$WORK/fp.vatbc")
echo "vm_fnptr: C=$rc x86=$rx vm=$rv (expect 22)"
[ "$rc" -eq 22 ] || fail "C fn-ptr != 22 ($rc)"
[ "$rx" -eq 22 ] || fail "x86 fn-ptr != 22 ($rx)"
[ "$rv" -eq 22 ] || fail "VM fn-ptr != 22 ($rv)"

# ---- argc (2 extra program args -> argc == 3 on every backend) ----
A="$SRC_ROOT/tests/fixtures/vm_argc.vatr"
VATR_TARGET=c VATR_IN="$A" VATR_OUT="$WORK/ar.c" "$MOTHER" 2>/dev/null; gcc -w -o "$WORK/arc" "$WORK/ar.c" 2>/dev/null
rac=$(run_rc "$WORK/arc" x y)
VATR_TARGET=x86 VATR_IN="$A" VATR_OUT="$WORK/ar.s" "$MOTHER" 2>/dev/null; as "$WORK/ar.s" -o "$WORK/ar.o" 2>/dev/null; gcc -no-pie -o "$WORK/arx" "$WORK/ar.o" 2>/dev/null
rax=$(run_rc "$WORK/arx" x y)
VATR_IN="$A" VATR_OUT="$WORK/ar.vatbc" "$MOTHER" 2>/dev/null
rav=$(run_rc "$VATRVM" "$WORK/ar.vatbc" x y)
echo "vm_argc: C=$rac x86=$rax vm=$rav (expect 3)"
[ "$rac" -eq 3 ] || fail "C argc != 3 ($rac)"
[ "$rax" -eq 3 ] || fail "x86 argc != 3 ($rax)"
[ "$rav" -eq 3 ] || fail "VM argc != 3 ($rav)"

echo "PASS: VM fn-ptr + argc/argv match C/x86"
