#!/bin/sh
# Batch 93 (#2): x86 `expr as ty` integer casts must match C and VM. The x86
# backend used to emit "unsupported expr" (garbage) for `as`. C semantics:
# truncate to the target width, extend per the target's signedness.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
F="$SRC_ROOT/tests/fixtures/as_cast.vatr"

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/f.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/fc" "$WORK/f.c" 2>/dev/null
rc=$(run_rc "$WORK/fc")

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/f.s" "$MOTHER" 2>/dev/null
as "$WORK/f.s" -o "$WORK/f.o" 2>/dev/null
gcc -no-pie -o "$WORK/fx" "$WORK/f.o" 2>/dev/null
rx=$(run_rc "$WORK/fx")

VATR_IN="$F" VATR_OUT="$WORK/f.vatbc" "$MOTHER" 2>/dev/null
rv=$(run_rc "$VATRVM" "$WORK/f.vatbc")

echo "as_cast: C=$rc x86=$rx vm=$rv (expect 240)"
[ "$rc" -eq 240 ] || fail "C != 240 ($rc)"
[ "$rx" -eq 240 ] || fail "x86 != 240 ($rx)"
[ "$rv" -eq 240 ] || fail "vm != 240 ($rv)"
echo "PASS: x86 as-cast matches C/VM"
