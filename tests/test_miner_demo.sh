#!/bin/sh
# Batch 82: miner_demo end-to-end (args + parallel SHA-NI + stats output).
# Deterministic; native output == C output; VM rejects.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
M="$WORK/mother"; F="$SRC_ROOT/examples/miner_demo.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$M" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -O2 -pthread -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$M" 2>/dev/null
gcc -O2 -pthread -o "$WORK/c" "$WORK/c.c" 2>/dev/null
o1=$("$WORK/n" --threads=2 --nonce-count=8000)
o2=$("$WORK/n" --threads=2 --nonce-count=8000)
oc=$("$WORK/c" --threads=2 --nonce-count=8000)
echo "native: $o1"
echo "native: $o2"
echo "C     : $oc"
[ "$o1" = "$o2" ] || fail "native not deterministic"
[ "$o1" = "$oc" ] || fail "native != C output"
echo "$o1" | grep -q "threads=2 total=8000 found=" || fail "bad output format"
set +e; VATR_IN="$F" VATR_OUT="$WORK/vm.vatbc" "$M" >/dev/null 2>&1; vrc=$?; set -e
[ "$vrc" -ne 0 ] || fail "VM compile unexpectedly succeeded"
echo "PASS: miner_demo deterministic; native==C; VM rejects"
