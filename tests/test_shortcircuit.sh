#!/bin/sh
# Short-circuit `&&` / `||` regression test.
#
# The LLVM-built C seed (build/vatricc) needs a larger stack than the default
# 8 MB to compile the self-hosted source; raise it for the seed runs below.
ulimit -s 65536 2>/dev/null || true
#
# The self-hosted compiler must lower `&&` / `||` to control flow (branch on the
# lhs, evaluate the rhs only if it can change the result) on ALL its backends:
#   - native x86-64 (std/backend)     -> as + gcc
#   - C            (std/cemit)        -> gcc
#   - VM           (std/codegen)      -> vatrvm
#
# The fixture's side effects make the difference observable: correct
# short-circuit exits 30, an eager `&`/`|` (the old VM bug) exits 50, and an
# eager `&&` that dereferences the null np()[0] would crash.
set -eu

SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

VATRICC="$1"   # C seed compiler (build/vatricc)
VATRVM="$2"    # VM interpreter (build/vatrvm)

F="$SRC_ROOT/tests/fixtures/shortcircuit.vatr"
EXPECT=30

"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother"
MOTHER="$WORK/mother"

run_rc() {
    set +e
    "$@" >/dev/null 2>&1
    rc=$?
    set -e
    echo "$rc"
}

# native x86-64
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/x.s" "$MOTHER"
as -o "$WORK/x.o" "$WORK/x.s"
gcc -no-pie -o "$WORK/x" "$WORK/x.o"
r_native=$(run_rc "$WORK/x")

# C backend
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/x.c" "$MOTHER"
gcc -O2 -o "$WORK/xc" "$WORK/x.c"
r_c=$(run_rc "$WORK/xc")

# VM backend (self-hosted codegen -> bytecode -> vatrvm)
VATR_IN="$F" VATR_OUT="$WORK/x.vatbc" "$MOTHER"
r_vm=$(run_rc "$VATRVM" "$WORK/x.vatbc")

echo "shortcircuit: native=$r_native c=$r_c vm=$r_vm (expect $EXPECT)"

fail=0
if [ "$r_native" -ne "$EXPECT" ]; then echo "FAIL: native short-circuit ($r_native)" >&2; fail=1; fi
if [ "$r_c" -ne "$EXPECT" ]; then echo "FAIL: C short-circuit ($r_c)" >&2; fail=1; fi
if [ "$r_vm" -ne "$EXPECT" ]; then echo "FAIL: VM short-circuit ($r_vm)" >&2; fail=1; fi
if [ "$fail" -ne 0 ]; then exit 1; fi
echo "PASS: && / || short-circuit consistent on native/C/VM"
