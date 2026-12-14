#!/usr/bin/env bash
# test_native_bootstrap.sh -- native x86-64 self-hosting fixed point.
#
# Proves the NATIVE backend bootstraps INDEPENDENTLY of the C backend: the
# compiler emits x86-64 assembly directly (std/backend/x86_64.vatr); `as`
# assembles and `gcc` is used only as a LINKER (never to generate code from C).
#
#   stage1 (vatricc_native)        = mother(x86)  -> asm -> as+gcc
#   stage2 (vatricc_native_stage2) = stage1(x86)  -> asm -> as+gcc
#   stage3 asm                     = stage2(x86)  -> asm
#
# Fixed point: stage2.s == stage3.s byte-for-byte (the native compiler
# reproduces its own compilation output). stage2 then compiles real fixtures and
# must match the known cross-backend results.
#
# The LLVM-built seed (build/vatricc) needs a large stack to compile the deeply
# nested self-hosted source; the gcc-built / native compilers do not.
ulimit -s 65536 2>/dev/null || true
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

MOTHER="$WORK/mother"
NATIVE1="$WORK/vatricc_native"
NATIVE2="$WORK/vatricc_native_stage2"
S1="$WORK/stage1.s"
S2="$WORK/stage2.s"
S3="$WORK/stage3.s"

fail() { echo "FAIL: $*" >&2; exit 1; }
pass() { echo "PASS: $*"; }

echo "=== Vatric NATIVE Bootstrap Fixed-Point Test ==="
echo "workdir: $WORK"
echo

# ---- Stage 0: seed compiler + VM ----
if [ ! -x build/vatricc ] || [ ! -x build/vatrvm ]; then
  echo "[0/7] Building seed compiler + VM from source..."
  cmake -S . -B build >/dev/null 2>&1 || fail "cmake configure failed"
  cmake --build build --target vatricc vatrvm >/dev/null 2>&1 || fail "seed build failed"
fi
[ -x build/vatricc ] || fail "seed compiler missing"
pass "seed compiler + VM present"

# ---- Stage 1: build the mother compiler ----
echo "[1/7] Building mother compiler..."
build/vatricc std/compiler/main.vatr -o "$MOTHER" 2>/dev/null || fail "mother build failed"
[ -x "$MOTHER" ] || fail "mother not produced"
pass "mother built"

# ---- Stage 2: regenerate selfhost.vatr ----
echo "[2/7] Regenerating selfhost.vatr..."
python3 std/compiler/selfhost_merge.py >/dev/null 2>&1 || fail "selfhost_merge.py failed"
pass "selfhost.vatr regenerated ($(wc -c <std/compiler/selfhost.vatr) bytes)"

# ---- Stage 3: mother (x86) compiles selfhost.vatr -> asm -> native1 ----
echo "[3/7] Mother -> x86 asm -> vatricc_native (stage1)..."
VATR_TARGET=x86 VATR_IN=std/compiler/selfhost.vatr VATR_OUT="$S1" "$MOTHER" 2>/dev/null \
  || fail "mother could not emit x86 asm for selfhost.vatr"
[ -s "$S1" ] || fail "stage1.s empty"
as -o "$WORK/s1.o" "$S1" 2>/dev/null || fail "as failed on stage1.s"
gcc -no-pie -o "$NATIVE1" "$WORK/s1.o" 2>/dev/null || fail "gcc link failed (stage1)"
[ -x "$NATIVE1" ] || fail "vatricc_native not produced"
pass "vatricc_native built from $(wc -c <"$S1") B of asm"

# ---- Stage 4: native1 (x86) compiles selfhost.vatr -> stage2 ----
echo "[4/7] vatricc_native -> x86 asm -> vatricc_native_stage2..."
VATR_TARGET=x86 VATR_IN=std/compiler/selfhost.vatr VATR_OUT="$S2" "$NATIVE1" 2>/dev/null \
  || fail "vatricc_native could not emit x86 asm"
[ -s "$S2" ] || fail "stage2.s empty"
as -o "$WORK/s2.o" "$S2" 2>/dev/null || fail "as failed on stage2.s"
gcc -no-pie -o "$NATIVE2" "$WORK/s2.o" 2>/dev/null || fail "gcc link failed (stage2)"
[ -x "$NATIVE2" ] || fail "vatricc_native_stage2 not produced"
pass "vatricc_native_stage2 built"

# ---- Stage 5: native2 (x86) compiles selfhost.vatr -> stage3 asm ----
echo "[5/7] vatricc_native_stage2 -> x86 asm (stage3)..."
VATR_TARGET=x86 VATR_IN=std/compiler/selfhost.vatr VATR_OUT="$S3" "$NATIVE2" 2>/dev/null \
  || fail "vatricc_native_stage2 could not emit x86 asm"
[ -s "$S3" ] || fail "stage3.s empty"
pass "stage3.s generated ($(wc -c <"$S3") B)"

# ---- Stage 6: THE NATIVE FIXED POINT -- stage2.s == stage3.s ----
echo "[6/7] Verifying NATIVE FIXED POINT (stage2.s == stage3.s)..."
if diff -q "$S2" "$S3" >/dev/null 2>&1; then
  pass "NATIVE FIXED POINT holds: stage2.s == stage3.s (byte-identical)"
else
  echo "--- diff (first 40 lines) ---" >&2
  diff "$S2" "$S3" | head -40 >&2 || true
  fail "NATIVE FIXED POINT BROKEN: stage2.s != stage3.s"
fi

# ---- Stage 7: stage2 compiles real fixtures, exit codes must match ----
echo "[7/7] stage2 compiles fixtures (native x86) and they run correctly..."
check_fixture() {   # check_fixture <name> <expected-rc>
  local name="$1" exp="$2"
  local f="tests/fixtures/$name.vatr"
  VATR_TARGET=x86 VATR_IN="$f" VATR_OUT="$WORK/$name.s" "$NATIVE2" 2>/dev/null \
    || fail "stage2 could not compile $name"
  as -o "$WORK/$name.o" "$WORK/$name.s" 2>/dev/null || fail "as failed on $name"
  gcc -no-pie -o "$WORK/$name" "$WORK/$name.o" 2>/dev/null || fail "link failed on $name"
  set +e
  "$WORK/$name" >/dev/null 2>&1
  local rc=$?
  set -e
  [ "$rc" -eq "$exp" ] || fail "$name returned $rc, expected $exp"
  pass "$name -> $rc"
}
check_fixture enum_match 159
check_fixture rand_nest_loop 206
check_fixture memory_hard 96

# ---- Stage 8: static stack-alignment scan (the P0-2 invariant) ----
# A passing test only proves the UB did not happen to fault; the generated asm
# must also be ABI-clean. Scan stage1.s and stage3.s with the CFG mod-16
# analyzer: zero `call` instructions may execute with rsp % 16 != 0.
echo "[8/8] Static stack-alignment scan (scripts/check_align.py)..."
python3 scripts/check_align.py "$S1" >/dev/null || fail "stage1.s has misaligned call sites"
python3 scripts/check_align.py "$S3" >/dev/null || fail "stage3.s has misaligned call sites"
pass "0 misaligned call sites in stage1.s and stage3.s"

echo
echo "=============================================="
echo "  NATIVE SELF-HOSTING FIXED POINT: INTACT"
echo "=============================================="
exit 0
