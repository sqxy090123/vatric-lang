#!/bin/sh
# Memory-hard kernel regression (Scrypt ROMix-style).
#
# memory_hard.vatr fills a 1 MB global scratchpad (.bss) and does 10000
# dependent random read-modify-write passes. All three backends must agree on
# the checksum (exit code 96) -- the memory-bandwidth-bound access pattern is
# identical, only the storage strategy differs (native .bss, C file-scope array,
# VM heap-allocated global). The native wall-clock time is printed as a baseline.
#
# Uses the self-hosted compiler (mother from main.vatr, then native); the LLVM
# bootstrap seed does not parse top-level array globals.
ulimit -s 65536 2>/dev/null || true
set -eu

SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

VATRICC="$1"   # C seed compiler (build/vatricc)
VATRVM="$2"    # VM interpreter (build/vatrvm)

"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother"
MOTHER="$WORK/mother"
VATR_TARGET=x86 VATR_IN="$SRC_ROOT/std/compiler/selfhost.vatr" VATR_OUT="$WORK/sh.s" "$MOTHER"
as -o "$WORK/sh.o" "$WORK/sh.s"
gcc -no-pie -o "$WORK/native" "$WORK/sh.o"
NATIVE="$WORK/native"

F="$SRC_ROOT/tests/fixtures/memory_hard.vatr"
run_rc() {   # run_rc <cmd...>; echoes the exit code
    set +e
    "$@" >/dev/null 2>&1
    rc=$?
    set -e
    echo "$rc"
}

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$NATIVE"
gcc -O2 -o "$WORK/c" "$WORK/c.c"
rc_c=$(run_rc "$WORK/c")

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$NATIVE"
as -o "$WORK/n.o" "$WORK/n.s"
gcc -no-pie -o "$WORK/n" "$WORK/n.o"
t0=$(date +%s%N)
rc_n=$(run_rc "$WORK/n")
t1=$(date +%s%N)

VATR_IN="$F" VATR_OUT="$WORK/v.vatbc" "$NATIVE"
rc_v=$(run_rc "$VATRVM" "$WORK/v.vatbc")

echo "memory_hard: C=$rc_c x86=$rc_n vm=$rc_v (expect 96); native time=$(( (t1-t0)/1000000 ))ms"
if [ "$rc_c" -ne 96 ] || [ "$rc_n" -ne 96 ] || [ "$rc_v" -ne 96 ]; then
    echo "FAIL: memory_hard"
    exit 1
fi
echo "PASS: memory_hard"
