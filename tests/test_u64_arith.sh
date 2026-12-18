#!/bin/sh
# Batch 43/44 regression: 64-bit arithmetic parity.
#  1) u64_arith.vatr: full 64-bit compare (via write) native == C backend == C twin.
#  2) vm_u64_shr.vatr: u64 `>>` logical on native, C backend AND the VM
#     (exit 128; an arithmetic shift would be 255) -- this is the VM SHR/USHR check.
# VM is excluded from (1) only because that fixture uses the raw `write` native,
# which the VM does not expose; (2) runs on the VM using only the exit code.
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
VATRVM="${2:-$SRC_ROOT/build/vatrvm}"
ulimit -s 65536 2>/dev/null || true
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail() { echo "FAIL: $*" >&2; exit 1; }

# ---- 1) full 64-bit u64 arithmetic: native vs C backend vs C twin ----
F="$SRC_ROOT/tests/fixtures/u64_arith.vatr"
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
"$WORK/n" > "$WORK/n.bin" 2>/dev/null || true
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/cb" "$WORK/c.c" 2>/dev/null; "$WORK/cb" > "$WORK/cb.bin" 2>/dev/null || true
gcc -O2 -o "$WORK/ct" "$SRC_ROOT/tests/u64_arith.c" 2>/dev/null; "$WORK/ct" > "$WORK/ct.bin" 2>/dev/null || true
echo "u64_arith native=$(od -An -tx8 "$WORK/n.bin") C-bknd=$(od -An -tx8 "$WORK/cb.bin") C-twin=$(od -An -tx8 "$WORK/ct.bin")"
cmp -s "$WORK/n.bin" "$WORK/ct.bin" || fail "u64_arith: native != C twin"
cmp -s "$WORK/cb.bin" "$WORK/ct.bin" || fail "u64_arith: C backend != C twin"

# ---- 2) u64 >> logical on native / C backend / VM (exit code) ----
FS="$SRC_ROOT/tests/fixtures/vm_u64_shr.vatr"
run_rc() { set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
VATR_TARGET=x86 VATR_IN="$FS" VATR_OUT="$WORK/vs.s" "$MOTHER" 2>/dev/null
as "$WORK/vs.s" -o "$WORK/vs.o" 2>/dev/null; gcc -no-pie -o "$WORK/vs_n" "$WORK/vs.o" 2>/dev/null
rn=$(run_rc "$WORK/vs_n")
VATR_TARGET=c VATR_IN="$FS" VATR_OUT="$WORK/vs.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/vs_c" "$WORK/vs.c" 2>/dev/null
rcb=$(run_rc "$WORK/vs_c")
VATR_IN="$FS" VATR_OUT="$WORK/vs.vatbc" "$MOTHER" 2>/dev/null
rv=$(run_rc "$VATRVM" "$WORK/vs.vatbc")
echo "vm_u64_shr native=$rn C-bknd=$rcb VM=$rv (want 128 = logical)"
[ "$rn" = "128" ] || fail "vm_u64_shr native=$rn (want 128, logical shift)"
[ "$rcb" = "128" ] || fail "vm_u64_shr C backend=$rcb (want 128)"
[ "$rv" = "128" ] || fail "vm_u64_shr VM=$rv (want 128; 255 = arithmetic sar bug)"
echo "PASS: u64_arith (native==C==C-twin) + vm_u64_shr (native==C==VM==128)"
