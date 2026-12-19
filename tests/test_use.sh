#!/bin/sh
# Batch 65: `use "path";` module inclusion (AST-level merge in the driver).
# Covers: basic include, nested use (a->b->c), duplicate-use dedup, cyclic-use
# error, duplicate-symbol (conflict) error, and missing-file error. Native and
# C backends must agree on the successful programs.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; U="$SRC_ROOT/tests/fixtures/use"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }

# Compile a fixture to both backends, run each, echo "<native> <C>".
both(){
    f="$1"; tag="$2"
    VATR_TARGET=x86 VATR_IN="$f" VATR_OUT="$WORK/$tag.s" "$MOTHER" 2>/dev/null
    as "$WORK/$tag.s" -o "$WORK/$tag.o" 2>/dev/null
    gcc -no-pie -o "$WORK/$tag.n" "$WORK/$tag.o" 2>/dev/null
    rn=$(run_rc "$WORK/$tag.n")
    VATR_TARGET=c VATR_IN="$f" VATR_OUT="$WORK/$tag.c" "$MOTHER" 2>/dev/null
    gcc -O0 -o "$WORK/$tag.cbin" "$WORK/$tag.c" 2>/dev/null
    rc=$(run_rc "$WORK/$tag.cbin")
    echo "$rn $rc"
}

# 1) basic include: expect 3
r=$(both "$U/use_main.vatr" m); rn=${r% *}; rc=${r#* }
echo "use basic: native=$rn C=$rc (expect 3)"
[ "$rn" -eq 3 ] || fail "basic native != 3"
[ "$rc" -eq 3 ] || fail "basic C != 3"

# 2) nested use a->b->c: expect 9
r=$(both "$U/nest/a.vatr" n); rn=${r% *}; rc=${r#* }
echo "use nested: native=$rn C=$rc (expect 9)"
[ "$rn" -eq 9 ] || fail "nested native != 9"
[ "$rc" -eq 9 ] || fail "nested C != 9"

# 3) duplicate use (same file twice) dedups -> expect 7
r=$(both "$U/dup.vatr" d); rn=${r% *}; rc=${r#* }
echo "use dup: native=$rn C=$rc (expect 7)"
[ "$rn" -eq 7 ] || fail "dup native != 7"
[ "$rc" -eq 7 ] || fail "dup C != 7"

# 4) cyclic use -> compile error (nonzero)
set +e; VATR_TARGET=c VATR_IN="$U/cyc_a.vatr" VATR_OUT="$WORK/cyc.c" "$MOTHER" >/dev/null 2>&1; rb=$?; set -e
echo "use cycle: rc=$rb (expect nonzero)"; [ "$rb" -ne 0 ] || fail "cyclic use not rejected"

# 5) duplicate symbol across files -> compile error (nonzero)
set +e; VATR_TARGET=c VATR_IN="$U/conflict.vatr" VATR_OUT="$WORK/conf.c" "$MOTHER" >/dev/null 2>&1; rb=$?; set -e
echo "use conflict: rc=$rb (expect nonzero)"; [ "$rb" -ne 0 ] || fail "duplicate symbol not rejected"

# 6) missing file -> compile error (nonzero)
set +e; VATR_TARGET=c VATR_IN="$U/missing.vatr" VATR_OUT="$WORK/miss.c" "$MOTHER" >/dev/null 2>&1; rb=$?; set -e
echo "use missing: rc=$rb (expect nonzero)"; [ "$rb" -ne 0 ] || fail "missing use file not rejected"

echo "PASS: use inclusion (basic/nested/dup ok; cycle/conflict/missing rejected)"
