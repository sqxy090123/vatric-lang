#!/bin/sh
# Batch 78: function values + indirect calls. C, x86 and (Batch 96) the VM all
# run them correctly and agree.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
VATRVM="${2:-$SRC_ROOT/build/vatrvm}"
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
    VATR_IN="$src" VATR_OUT="$WORK/$name.vatbc" "$MOTHER" 2>/dev/null
    rv=$(run_rc "$VATRVM" "$WORK/$name.vatbc")
    echo "$name: native=$rn C=$rc VM=$rv (expect $want)"
    [ "$rn" -eq "$want" ] || fail "$name native != $want ($rn)"
    [ "$rc" -eq "$want" ] || fail "$name C != $want ($rc)"
    [ "$rv" -eq "$want" ] || fail "$name VM != $want ($rv)"
}
check_case fn_indirect "$SRC_ROOT/tests/fixtures/fn_indirect.vatr" 50
check_case fn_struct "$SRC_ROOT/tests/fixtures/fn_struct.vatr" 10
check_case fn_reassign "$SRC_ROOT/tests/fixtures/fn_reassign.vatr" 6
check_case fn_struct_array "$SRC_ROOT/tests/fixtures/fn_struct_array.vatr" 16
echo "PASS: function values/indirect calls (native==C==VM)"
