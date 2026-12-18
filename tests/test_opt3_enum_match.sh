#!/bin/sh
# Batch 38: opt3 regression for the cemit inline/enum-match type-loss bug.
# Compiles tests/fixtures/enum_inline_opt3.vatr at VATR_OPT=3 (C backend). Before
# the Batch 37 fix this emitted `(op).tag` on a payload-less enum -> gcc error.
# The C must compile and run, returning 7 (opt0 too, as a sanity check).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother"
MOTHER="$WORK/mother"
F="$SRC_ROOT/tests/fixtures/enum_inline_opt3.vatr"
run_rc() { set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
for o in 0 3; do
  VATR_OPT=$o VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/e$o.c" "$MOTHER" \
    || { echo "FAIL: opt$o C emit failed"; exit 1; }
  gcc -w -o "$WORK/e$o" "$WORK/e$o.c" 2>"$WORK/e$o.err" \
    || { echo "FAIL: opt$o C did not compile:"; sed -n '1,4p' "$WORK/e$o.err"; exit 1; }
  rc=$(run_rc "$WORK/e$o")
  [ "$rc" -eq 7 ] || { echo "FAIL: opt$o returned $rc, expected 7"; exit 1; }
  echo "opt$o: C compiled + ran -> $rc"
done
echo "PASS: opt3_enum_match"
