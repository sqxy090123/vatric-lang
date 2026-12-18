#!/bin/sh
# Batch 45: cpu_has("aes"|"sha") feature detection. native (CPUID) and C
# (__builtin_cpu_supports) must agree on this host; the VM has no CPUID and
# returns 0 (scalar fallback). Host-independent: assert native == C, VM == 0.
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
ulimit -s 65536 2>/dev/null || true
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/cpu_has.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/c.s" "$MOTHER" 2>/dev/null
as "$WORK/c.s" -o "$WORK/c.o" 2>/dev/null; gcc -no-pie -o "$WORK/cn" "$WORK/c.o" 2>/dev/null
rn=$(run_rc "$WORK/cn")
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/cc" "$WORK/c.c" 2>/dev/null; rcb=$(run_rc "$WORK/cc")
VATR_IN="$F" VATR_OUT="$WORK/c.vatbc" "$MOTHER" 2>/dev/null; rv=$(run_rc "$VATRVM" "$WORK/c.vatbc")
echo "cpu_has native=$rn C=$rcb VM=$rv (native==C, VM=0)"
[ "$rn" = "$rcb" ] || fail "native ($rn) != C ($rcb): CPUID vs __builtin_cpu_supports disagree"
[ "$rv" = "0" ] || fail "VM cpu_has=$rv (want 0)"
echo "PASS: cpu_has (native==C=$rn, VM=0)"
