#!/bin/sh
# Batch 63: -O4 iterative optimization (fixed-point loop over the opt3 pipeline).
# Checks: (1) -O4 is correct (CTFE program still folds to 134); (2) for a program
# where opt3 is already a fixed point, -O4 produces the SAME code as -O3
# (idempotent => equivalent); (3) compilation terminates (converges or stops at
# the 5-round cap) for a larger program.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }

# (1) CTFE program at -O4 must still fold to 134
F="$SRC_ROOT/tests/fixtures/ctfe.vatr"
VATR_OPT=4 VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c4.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c4" "$WORK/c4.c" 2>/dev/null
r4=$(run_rc "$WORK/c4")
[ "$r4" -eq 134 ] || fail "-O4 CTFE result != 134 (rc=$r4)"

# (2) idempotent program: -O3 and -O4 must emit identical x86
P="$WORK/idem.vatr"
cat > "$P" <<'EOF'
i64 f(i64 x) { return x * 3 + 1; }
i64 main() { i64 s = 0; i64 i = 0; while (i < 10) { s = s + f(i); i = i + 1; } return s & 0xFF; }
EOF
VATR_OPT=3 VATR_TARGET=x86 VATR_IN="$P" VATR_OUT="$WORK/o3.s" "$MOTHER" 2>/dev/null
VATR_OPT=4 VATR_TARGET=x86 VATR_IN="$P" VATR_OUT="$WORK/o4.s" "$MOTHER" 2>/dev/null
cmp -s "$WORK/o3.s" "$WORK/o4.s" || fail "-O4 differs from -O3 on an opt3-fixed-point program"

# (3) larger program at -O4 terminates and is correct
VATR_OPT=4 VATR_TARGET=x86 VATR_IN="$SRC_ROOT/examples/rsa_bench.vatr" VATR_OUT="$WORK/r4.s" "$MOTHER" 2>/dev/null
as "$WORK/r4.s" -o "$WORK/r4.o" 2>/dev/null; gcc -no-pie -o "$WORK/r4" "$WORK/r4.o" 2>/dev/null
rr=$(run_rc "$WORK/r4")
[ "$rr" -eq 31 ] || fail "-O4 RSA result != 31 (rc=$rr)"
echo "PASS: o4 (CTFE 134, -O3==-O4 on fixed point, RSA 31)"
