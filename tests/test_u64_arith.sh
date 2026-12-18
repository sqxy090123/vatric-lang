#!/bin/sh
# Batch 43 regression: 64-bit arithmetic parity (native vs C backend vs C twin).
# u64 `>>` must be logical (high bit set -> high bits 0), 64-bit multiply exact.
# Compares the full 64-bit checksum byte-for-byte (an 8-bit exit would hide a
# high-bit-only difference). VM excluded: its SHR opcode is arithmetic in src/vm.
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
ulimit -s 65536 2>/dev/null || true
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
F="$SRC_ROOT/tests/fixtures/u64_arith.vatr"
fail() { echo "FAIL: $*" >&2; exit 1; }

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null
gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
"$WORK/n" > "$WORK/n.bin" 2>/dev/null || true

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/cb" "$WORK/c.c" 2>/dev/null
"$WORK/cb" > "$WORK/cb.bin" 2>/dev/null || true

gcc -O2 -o "$WORK/ct" "$SRC_ROOT/tests/u64_arith.c" 2>/dev/null
"$WORK/ct" > "$WORK/ct.bin" 2>/dev/null || true

echo "native=$(od -An -tx8 "$WORK/n.bin")  C-bknd=$(od -An -tx8 "$WORK/cb.bin")  C-twin=$(od -An -tx8 "$WORK/ct.bin")"
cmp -s "$WORK/n.bin" "$WORK/ct.bin" || fail "native != C twin (u64 shift/multiply bug)"
cmp -s "$WORK/cb.bin" "$WORK/ct.bin" || fail "C backend != C twin"
echo "PASS: u64_arith (native == C backend == C twin)"
