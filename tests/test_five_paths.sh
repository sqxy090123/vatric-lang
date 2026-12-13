#!/bin/sh
# Five-path semantic-consistency regression test.
#
# The LLVM-built C seed (build/vatricc) needs a larger stack than the default
# 8 MB to compile the self-hosted source; raise it for the seed runs below.
ulimit -s 65536 2>/dev/null || true
#
# The SAME source must yield the SAME exit code through every backend path:
#   1. mother  (self-hosted compiler, C build)        -> C source -> gcc
#   2. native  (self-hosted compiler, built by mother) -> C source -> gcc
#   3. native  -> x86-64 asm -> as + gcc (linker)
#   4. C seed compiler (build/vatricc) -> VM bytecode -> vatrvm
#   5. native  -> VM bytecode -> vatrvm
#
# This is the cross-backend agreement guard: any one backend disagreeing with
# the others (the class of bug that produced enum_match=2 on the self-hosted VM
# path, or the cemit scoping/nested-match crashes) fails this test.
set -eu

SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

VATRICC="$1"   # C seed compiler (build/vatricc)
VATRVM="$2"    # VM interpreter (build/vatrvm)

# 0) Toolchain: mother (self-hosted compiler compiled by the C seed), then the
#    native compiler (mother compiles selfhost.vatr to x86 asm -> as -> gcc).
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother"
MOTHER="$WORK/mother"

VATR_TARGET=x86 VATR_IN="$SRC_ROOT/std/compiler/selfhost.vatr" VATR_OUT="$WORK/sh.s" "$MOTHER"
as -o "$WORK/sh.o" "$WORK/sh.s"
gcc -no-pie -o "$WORK/native" "$WORK/sh.o"
NATIVE="$WORK/native"

run_rc() {   # run_rc <binary-or-command...>; echoes the exit code
    set +e
    "$@" >/dev/null 2>&1
    rc=$?
    set -e
    echo "$rc"
}

# Fixtures chosen to run on ALL five paths. The C-seed VM lacks && / || and
# structs, so arith/flow/fields/enum_firstclass are out; enum_match (enums +
# match) and rand_nest_loop (loops + arithmetic) exercise the consistency we
# care about and run everywhere. (sha256_bench also agrees on all 5 paths but
# is ~9s under the interpreter, so it is left out of the fast CI guard.)
FIXTURES="enum_match rand_nest_loop"
fail=0
for name in $FIXTURES; do
    F="$SRC_ROOT/tests/fixtures/$name.vatr"

    # 1) mother -> C -> gcc
    VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/p1.c" "$MOTHER"
    gcc -O2 -o "$WORK/p1" "$WORK/p1.c"
    r1=$(run_rc "$WORK/p1")

    # 2) native -> C -> gcc
    VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/p2.c" "$NATIVE"
    gcc -O2 -o "$WORK/p2" "$WORK/p2.c"
    r2=$(run_rc "$WORK/p2")

    # 3) native -> x86-64 asm -> as + gcc
    VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/p3.s" "$NATIVE"
    as -o "$WORK/p3.o" "$WORK/p3.s"
    gcc -no-pie -o "$WORK/p3" "$WORK/p3.o"
    r3=$(run_rc "$WORK/p3")

    # 4) C seed -> VM -> vatrvm
    "$VATRICC" "$F" --backend=vm -o "$WORK/p4.vatbc"
    r4=$(run_rc "$VATRVM" "$WORK/p4.vatbc")

    # 5) native -> VM -> vatrvm
    VATR_IN="$F" VATR_OUT="$WORK/p5.vatbc" "$NATIVE"
    r5=$(run_rc "$VATRVM" "$WORK/p5.vatbc")

    echo "$name: C-mother=$r1 C-native=$r2 x86=$r3 vm-cseed=$r4 vm-native=$r5"
    if [ "$r1" -ne "$r2" ] || [ "$r1" -ne "$r3" ] || [ "$r1" -ne "$r4" ] || [ "$r1" -ne "$r5" ]; then
        echo "FAIL: five-path inconsistency for $name" >&2
        fail=1
    fi
done

if [ "$fail" -ne 0 ]; then
    exit 1
fi
echo "PASS: five-path consistency (enum_match/rand_nest_loop) across C / native x86-64 / VM"
