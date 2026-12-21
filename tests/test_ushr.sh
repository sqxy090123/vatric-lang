#!/bin/sh
# Batch 93 (#4): `u64 >> n` is a LOGICAL shift on every backend. The C-seed VM
# codegen emitted arithmetic SHR for unsigned kinds; the self-hosted codegen
# already picked USHR. Guards both VM paths plus C and x86.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
F="$SRC_ROOT/tests/fixtures/ushr.vatr"

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/f.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/fc" "$WORK/f.c" 2>/dev/null
rc=$(run_rc "$WORK/fc")

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/f.s" "$MOTHER" 2>/dev/null
as "$WORK/f.s" -o "$WORK/f.o" 2>/dev/null
gcc -no-pie -o "$WORK/fx" "$WORK/f.o" 2>/dev/null
rx=$(run_rc "$WORK/fx")

VATR_IN="$F" VATR_OUT="$WORK/f.vatbc" "$MOTHER" 2>/dev/null
rvn=$(run_rc "$VATRVM" "$WORK/f.vatbc")

"$VATRICC" "$F" --backend=vm -o "$WORK/fc.vatbc" 2>/dev/null
rvc=$(run_rc "$VATRVM" "$WORK/fc.vatbc")

echo "ushr: C=$rc x86=$rx vm-native=$rvn vm-cseed=$rvc (expect 128)"
[ "$rc" -eq 128 ] || fail "C != 128 ($rc)"
[ "$rx" -eq 128 ] || fail "x86 != 128 ($rx)"
[ "$rvn" -eq 128 ] || fail "vm-native != 128 ($rvn)"
[ "$rvc" -eq 128 ] || fail "vm-cseed != 128 ($rvc)"
echo "PASS: u64 >> is logical on all backends"
