#!/bin/sh
# Batch 73: use + generics boundary. A module defines a generic fn and a generic
# struct; the main file uses them across the module boundary and instantiates
# two element types. Box<i64>.val = add::<i64>(20,22) = 42; Box<byte>.val = 5
# => 47, native==C==VM.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
cat > "$WORK/mod.vatr" <<'EOF'
T add<T>(T a, T b) { return a + b; }
struct Box<T> { T val; }
EOF
cat > "$WORK/main.vatr" <<'EOF'
use "mod.vatr";
i64 main() {
    Box<i64> b;
    b.val = add::<i64>(20, 22);
    Box<byte> c;
    c.val = 5;
    return b.val + c.val;
}
EOF
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$WORK/main.vatr" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
rn=$(run_rc "$WORK/n")
VATR_TARGET=c VATR_IN="$WORK/main.vatr" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O0 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
rc=$(run_rc "$WORK/c")
echo "use_generic: native=$rn C=$rc (expect 47)"
[ "$rn" -eq 47 ] || fail "native != 47 (rc=$rn)"
[ "$rc" -eq 47 ] || fail "C != 47 (rc=$rc)"
if [ -x "$SRC_ROOT/build/vatrvm" ]; then
    VATR_IN="$WORK/main.vatr" VATR_OUT="$WORK/s.vatbc" "$MOTHER" 2>/dev/null
    rv=$(run_rc "$SRC_ROOT/build/vatrvm" "$WORK/s.vatbc"); echo "use_generic VM=$rv"
    [ "$rv" -eq 47 ] || fail "VM != 47 (rc=$rv)"
fi
echo "PASS: use_generic (native==C==VM==47)"
