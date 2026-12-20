#!/bin/sh
# Batch 74: main(i64 argc, byte** argv). C and native get real argc/argv from
# crt0. (The bytecode VM has no filesystem/argv plumbing -> not tested here.)
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/main_args.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
set +e; "$WORK/n" ab >/dev/null 2>&1; rn=$?; "$WORK/n" >/dev/null 2>&1; rn0=$?; set -e
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
set +e; "$WORK/c" ab >/dev/null 2>&1; rc=$?; "$WORK/c" >/dev/null 2>&1; rc0=$?; set -e
echo "main_args: native=$rn/$rn0 C=$rc/$rc0 (expect 3/0)"
[ "$rn" -eq 3 ] || fail "native argc!=3 ($rn)"
[ "$rc" -eq 3 ] || fail "C argc!=3 ($rc)"
[ "$rn0" -eq 0 ] || fail "native no-arg!=0 ($rn0)"
[ "$rc0" -eq 0 ] || fail "C no-arg!=0 ($rc0)"
echo "PASS: main_args (native==C)"
