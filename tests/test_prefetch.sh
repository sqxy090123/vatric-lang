#!/bin/sh
# Batch 44: prefetch(ptr, level) hint. native -> prefetcht0/t1/t2; C ->
# __builtin_prefetch; VM -> no-op. Must not change semantics (exit 42) and the
# native asm must contain a prefetch instruction.
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
ulimit -s 65536 2>/dev/null || true
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/prefetch.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/p.s" "$MOTHER" 2>/dev/null
grep -q "prefetcht" "$WORK/p.s" || fail "no prefetch instruction in native .s"
as "$WORK/p.s" -o "$WORK/p.o" 2>/dev/null; gcc -no-pie -o "$WORK/pn" "$WORK/p.o" 2>/dev/null
rn=$(run_rc "$WORK/pn")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/p.c" "$MOTHER" 2>/dev/null
grep -q "__builtin_prefetch" "$WORK/p.c" || fail "no __builtin_prefetch in C"
gcc -O2 -o "$WORK/pc" "$WORK/p.c" 2>/dev/null; rc_c=$(run_rc "$WORK/pc")
VATR_IN="$F" VATR_OUT="$WORK/p.vatbc" "$MOTHER" 2>/dev/null; rv=$(run_rc "$VATRVM" "$WORK/p.vatbc")
echo "prefetch native=$rn C=$rc_c VM=$rv"
[ "$rn" = "42" ] && [ "$rc_c" = "42" ] && [ "$rv" = "42" ] || fail "prefetch changed semantics (want 42 each)"
echo "PASS: prefetch (native prefetcht, C builtin, VM no-op; all 42)"
