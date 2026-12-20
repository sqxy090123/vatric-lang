#!/bin/sh
# Batch 78: function values + indirect calls. C and x86 run correctly; the VM
# backend must reject fn values with a clear compile-time error.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
check_case(){
    name="$1"; src="$2"; want="$3"
    VATR_TARGET=x86 VATR_IN="$src" VATR_OUT="$WORK/$name.s" "$MOTHER" 2>/dev/null
    as "$WORK/$name.s" -o "$WORK/$name.o" 2>/dev/null
    gcc -no-pie -o "$WORK/$name.n" "$WORK/$name.o" 2>/dev/null
    rn=$(run_rc "$WORK/$name.n")
    VATR_TARGET=c VATR_IN="$src" VATR_OUT="$WORK/$name.c" "$MOTHER" 2>/dev/null
    gcc -O0 -o "$WORK/$name.c.bin" "$WORK/$name.c" 2>/dev/null
    rc=$(run_rc "$WORK/$name.c.bin")
    echo "$name: native=$rn C=$rc (expect $want)"
    [ "$rn" -eq "$want" ] || fail "$name native != $want ($rn)"
    [ "$rc" -eq "$want" ] || fail "$name C != $want ($rc)"
}
check_case fn_indirect "$SRC_ROOT/tests/fixtures/fn_indirect.vatr" 50
check_case fn_struct "$SRC_ROOT/tests/fixtures/fn_struct.vatr" 10
check_case fn_reassign "$SRC_ROOT/tests/fixtures/fn_reassign.vatr" 6
check_case fn_struct_array "$SRC_ROOT/tests/fixtures/fn_struct_array.vatr" 16
# VM must reject fn values (nonzero compile, clear message).
set +e
VATR_IN="$SRC_ROOT/tests/fixtures/fn_indirect.vatr" VATR_OUT="$WORK/vm.vatbc" "$MOTHER" >"$WORK/vm.out" 2>&1
vrc=$?
set -e
grep -q "not supported on the VM backend" "$WORK/vm.out" || fail "VM did not reject fn values"
[ "$vrc" -ne 0 ] || fail "VM compile unexpectedly succeeded"
echo "PASS: function values/indirect calls (native==C; VM rejects)"
