#!/bin/sh
# Batch 69: file IO (stdlib/file.vatr). Write/read/size/empty/missing. Native and
# C must return 23. The bytecode VM is a sandboxed interpreter with no filesystem
# (no fopen), so file IO is intentionally native/C only and is skipped for VM.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/file.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -w -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "file: native=$rn C=$rc (23 = 0+11+1+11+0+0, &0xFF)"
[ "$rn" -eq 23 ] || fail "native file KAT != 23 (rc=$rn)"
[ "$rc" -eq 23 ] || fail "C file KAT != 23 (rc=$rc)"
echo "PASS: file (native==C==23; VM skipped -- no filesystem)"
