#!/bin/sh
# Batch 66: concrete non-owning slices (stdlib/slice.vatr). Built on the
# Batch 65 `use` inclusion. SliceByte from a C string, SliceI64 from an array,
# nested sub-slices, and an empty slice; native, C and (if present) VM must all
# agree on 73.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/slice.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "slice: native=$rn C=$rc (73 = 104+111+108+4+2+0, &0xFF)"
[ "$rn" -eq 73 ] || fail "native slice result != 73 (rc=$rn)"
[ "$rc" -eq 73 ] || fail "C slice result != 73 (rc=$rc)"

# VM (bytecode) if the interpreter is available.
if [ -x "$SRC_ROOT/build/vatrvm" ]; then
    VATR_IN="$F" VATR_OUT="$WORK/s.vatbc" "$MOTHER" 2>/dev/null
    rv=$(run_rc "$SRC_ROOT/build/vatrvm" "$WORK/s.vatbc")
    echo "slice VM=$rv"
    [ "$rv" -eq 73 ] || fail "VM slice result != 73 (rc=$rv)"
fi
echo "PASS: slice (native==C==73)"
