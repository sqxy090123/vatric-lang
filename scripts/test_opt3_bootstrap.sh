#!/usr/bin/env bash
# test_opt3_bootstrap.sh -- Batch 38: opt3 (VATR_OPT=3) self-hosting fixed point.
#
# Guards the Batch 37 fix (cemit registered match-arm binding types) against
# regression: the compiler must self-host under aggressive inlining.
#
#   C fixed point:     mother(opt3) -> sh1.c -> gcc -> boot1
#                      boot1(opt3)  -> sh2.c ;  require sh1.c == sh2.c
#   native 3-stage:    mother(opt3) -> stage1.s -> native1
#                      native1(opt3) -> stage2.s -> native2
#                      native2(opt3) -> stage3.s
#                      require stage1.s == stage2.s == stage3.s (byte-identical)
#
# The seed (build/vatricc) is the C frontend; it builds `mother` (std/ compiler),
# which is what actually performs opt3 inlining. Usage: test_opt3_bootstrap.sh
# [vatricc-path]   (default: build/vatricc)
ulimit -s 65536 2>/dev/null || true
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

SEED="${1:-build/vatricc}"
[ -x "$SEED" ] || { echo "FAIL: seed compiler '$SEED' not found/executable" >&2; exit 1; }

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

MOTHER="$WORK/mother"
BOOT1="$WORK/boot1_opt3"
N1="$WORK/native1_opt3"
N2="$WORK/native2_opt3"
SH="std/compiler/selfhost.vatr"

fail() { echo "FAIL: $*" >&2; exit 1; }
pass() { echo "PASS: $*"; }

echo "=== Vatric OPT3 Bootstrap Fixed-Point Test ==="
echo "workdir: $WORK"

# ---- Stage 1: mother compiler ----
echo "[1] Building mother compiler (seed)..."
"$SEED" std/compiler/main.vatr -o "$MOTHER" 2>/dev/null || fail "mother build failed"
[ -x "$MOTHER" ] || fail "mother not produced"
pass "mother built"

# ---- Stage 2: regenerate selfhost.vatr ----
echo "[2] Regenerating selfhost.vatr..."
python3 std/compiler/selfhost_merge.py >/dev/null 2>&1 || fail "selfhost_merge.py failed"
pass "selfhost.vatr regenerated ($(wc -c <"$SH") bytes)"

# ---- Stage 3: C fixed point (opt3) ----
echo "[3] C fixed point (opt3): mother -> sh1.c -> boot1; boot1 -> sh2.c..."
VATR_OPT=3 VATR_TARGET=c VATR_IN="$SH" VATR_OUT="$WORK/sh1.c" "$MOTHER" 2>/dev/null \
  || fail "mother(opt3) could not emit C"
[ -s "$WORK/sh1.c" ] || fail "sh1.c empty"
gcc -w "$WORK/sh1.c" -o "$BOOT1" 2>/dev/null || fail "gcc could not build boot1_opt3"
VATR_OPT=3 VATR_TARGET=c VATR_IN="$SH" VATR_OUT="$WORK/sh2.c" "$BOOT1" 2>/dev/null \
  || fail "boot1_opt3 could not emit C"
diff -q "$WORK/sh1.c" "$WORK/sh2.c" >/dev/null 2>&1 \
  || { diff "$WORK/sh1.c" "$WORK/sh2.c" | head -20 >&2 || true; fail "OPT3 C FIXED POINT BROKEN: sh1.c != sh2.c"; }
pass "OPT3 C FIXED POINT holds: sh1.c == sh2.c"

# ---- Stage 4-6: native three-stage fixed point (opt3) ----
echo "[4] native stage1 (opt3): mother -> stage1.s -> native1..."
VATR_OPT=3 VATR_TARGET=x86 VATR_IN="$SH" VATR_OUT="$WORK/s1.s" "$MOTHER" 2>/dev/null \
  || fail "mother(opt3) could not emit x86 asm"
as -o "$WORK/s1.o" "$WORK/s1.s" 2>/dev/null || fail "as failed on stage1.s"
gcc -no-pie -o "$N1" "$WORK/s1.o" 2>/dev/null || fail "gcc link failed (stage1)"
echo "[5] native stage2 (opt3): native1 -> stage2.s -> native2..."
VATR_OPT=3 VATR_TARGET=x86 VATR_IN="$SH" VATR_OUT="$WORK/s2.s" "$N1" 2>/dev/null \
  || fail "native1(opt3) could not emit x86 asm"
as -o "$WORK/s2.o" "$WORK/s2.s" 2>/dev/null || fail "as failed on stage2.s"
gcc -no-pie -o "$N2" "$WORK/s2.o" 2>/dev/null || fail "gcc link failed (stage2)"
echo "[6] native stage3 (opt3): native2 -> stage3.s..."
VATR_OPT=3 VATR_TARGET=x86 VATR_IN="$SH" VATR_OUT="$WORK/s3.s" "$N2" 2>/dev/null \
  || fail "native2(opt3) could not emit x86 asm"
diff -q "$WORK/s1.s" "$WORK/s2.s" >/dev/null 2>&1 || fail "OPT3 NATIVE FIXED POINT BROKEN: stage1.s != stage2.s"
diff -q "$WORK/s2.s" "$WORK/s3.s" >/dev/null 2>&1 || fail "OPT3 NATIVE FIXED POINT BROKEN: stage2.s != stage3.s"
pass "OPT3 NATIVE FIXED POINT holds: stage1.s == stage2.s == stage3.s"

echo
echo "=============================================="
echo "  OPT3 SELF-HOSTING FIXED POINT: INTACT"
echo "=============================================="
exit 0
