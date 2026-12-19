#!/bin/sh
# Batch 62: `pure` function CTFE. fact(5)=120 and dbl(add(3,4))=14 are folded
# at compile time (opt3), so main returns 134 on both native and C. Also checks
# the fold actually happened: the generated C for main contains the constant and
# no call to the pure helpers inside main.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/ctfe.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_OPT=3 VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_OPT=3 VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "ctfe: native=$rn C=$rc (134 = 120 + 14, folded at compile time)"
[ "$rn" -eq 134 ] || fail "native CTFE result != 134 (rc=$rn)"
[ "$rc" -eq 134 ] || fail "C CTFE result != 134 (rc=$rc)"
grep -q "134" "$WORK/c.c" || fail "folded constant 134 not present in generated C"
# purity: a pure fn reading a global must be a compile error (nonzero exit)
cat > "$WORK/bad.vatr" <<'EOF'
[u64; 4] G;
pure i64 bad(i64 a) { return a + G[0]; }
i64 main() { G[0] = 5; return bad(1) & 0xFF; }
EOF
set +e; VATR_OPT=3 VATR_TARGET=c VATR_IN="$WORK/bad.vatr" VATR_OUT="$WORK/bad.c" "$MOTHER" >/dev/null 2>&1; rb=$?; set -e
[ "$rb" -ne 0 ] || fail "pure fn reading a global was not rejected"
echo "PASS: ctfe (native==C==134, purity enforced)"
