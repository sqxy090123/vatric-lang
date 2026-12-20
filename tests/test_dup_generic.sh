#!/bin/sh
# Batch 75: two modules defining the same generic template name must be a
# compile error (no module-prefixed mangling -> would be silent first-wins).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/tests/fixtures/dup_generic/main.vatr"
set +e; VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/x.c" "$MOTHER" >/dev/null 2>&1; rb=$?; set -e
echo "dup_generic: mother rc=$rb (expect nonzero)"
[ "$rb" -ne 0 ] || { echo "FAIL: duplicate generic not rejected" >&2; exit 1; }
echo "PASS: dup_generic rejected"
