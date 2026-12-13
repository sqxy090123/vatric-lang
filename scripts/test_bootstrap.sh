#!/usr/bin/env bash
# test_bootstrap.sh -- Vatric self-hosting regression guard.
#
# The LLVM-built bootstrap seed (build/vatricc) recurses per AST-expression
# depth and needs more than the default 8 MB stack to compile the self-hosted
# source (whose expressions are deeply nested). The gcc-built product compiler
# does not. Raise the stack so the gate reflects the product, not the seed.
ulimit -s 65536 2>/dev/null || true
#
# This is the single most important CI gate. It verifies the SELF-HOSTING
# FIXED POINT: the compiler must be able to compile its own source, and the
# result must reproduce the mother compiler's output byte-for-byte.
#
# Stages:
#   1. Build the mother compiler (build/vatricc) from std/compiler/main.vatr.
#   2. Regenerate selfhost.vatr from the current language modules.
#   3. Mother compiler compiles selfhost.vatr  -> selfhost_mother.c
#   4. gcc selfhost_mother.c                   -> vatricc_bootstrapped (standalone)
#   5. vatricc_bootstrapped compiles selfhost.vatr -> selfhost_bootstrap.c
#   6. DIFF selfhost_mother.c vs selfhost_bootstrap.c  -> MUST be identical.
#   7. Bootstrap vatricc compiles a smoke program -> run -> check exit code.
#
# If stage 6 ever produces a diff, the fixed point is broken and the change
# MUST NOT be merged. This is what keeps Vatric genuinely self-hosting.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

MOTHER="$WORK/vatricc_mother"
BOOT="$WORK/vatricc_bootstrapped"
SELFHOST_VATR="$WORK/selfhost.vatr"
C_MOTHER="$WORK/selfhost_mother.c"
C_BOOT="$WORK/selfhost_bootstrap.c"

fail() { echo "FAIL: $*" >&2; exit 1; }
pass() { echo "PASS: $*"; }

echo "=== Vatric Bootstrap Fixed-Point Test ==="
echo "workdir: $WORK"
echo

# ---- Stage 0: build the seed C compiler if missing ----
# build/ is gitignored, so a fresh clone has no build/vatricc. The entire fixed
# point rests on this seed compiler (built from tracked src/ + CMakeLists.txt),
# so build it on demand to make the gate reproducible from a pure checkout --
# no pre-existing binary required.
if [ ! -x build/vatricc ] || [ ! -x build/vatrvm ]; then
  echo "[0/7] Building seed compiler (build/vatricc) + VM (build/vatrvm) from source..."
  cmake -S . -B build >/dev/null 2>&1 \
    || fail "cmake configure failed (needed to build seed compiler)"
  cmake --build build --target vatricc vatrvm >/dev/null 2>&1 \
    || fail "seed compiler / VM build failed"
  [ -x build/vatricc ] || fail "seed compiler not produced"
  [ -x build/vatrvm ] || fail "VM (vatrvm) not produced"
  pass "seed compiler + VM built"
else
  echo "[0/7] Seed compiler (build/vatricc) + VM (build/vatrvm) already present."
fi

# ---- Stage 1: build the mother compiler ----
echo "[1/7] Building mother compiler..."
build/vatricc std/compiler/main.vatr -o "$MOTHER" 2>/dev/null \
  || fail "mother compiler failed to build"
[ -x "$MOTHER" ] || fail "mother compiler not produced"
pass "mother compiler built"

# ---- Stage 2: regenerate selfhost.vatr ----
echo "[2/7] Regenerating selfhost.vatr..."
python3 std/compiler/selfhost_merge.py >/dev/null 2>&1 \
  || fail "selfhost_merge.py failed"
# Use the regenerated file so we test the CURRENT modules.
cp std/compiler/selfhost.vatr "$SELFHOST_VATR"
pass "selfhost.vatr regenerated ($(wc -c <"$SELFHOST_VATR") bytes)"

# ---- Stage 3: mother compiles selfhost.vatr -> C ----
echo "[3/7] Mother compiler -> selfhost_mother.c..."
VATR_TARGET=c VATR_IN="$SELFHOST_VATR" VATR_OUT="$C_MOTHER" "$MOTHER" 2>/dev/null \
  || fail "mother compiler could not compile selfhost.vatr"
[ -s "$C_MOTHER" ] || fail "selfhost_mother.c is empty"
pass "selfhost_mother.c generated ($(wc -c <"$C_MOTHER") bytes)"

# ---- Stage 4: gcc the mother C into a standalone bootstrap vatricc ----
echo "[4/7] gcc -> standalone vatricc_bootstrapped..."
gcc -w "$C_MOTHER" -o "$BOOT" 2>/dev/null \
  || fail "gcc could not compile selfhost_mother.c"
[ -x "$BOOT" ] || fail "vatricc_bootstrapped not produced"
pass "standalone vatricc_bootstrapped built ($(wc -c <"$BOOT") bytes)"

# ---- Stage 5: bootstrap vatricc compiles selfhost.vatr -> C ----
echo "[5/7] Bootstrap vatricc -> selfhost_bootstrap.c..."
VATR_TARGET=c VATR_IN="$SELFHOST_VATR" VATR_OUT="$C_BOOT" "$BOOT" 2>/dev/null \
  || fail "bootstrap vatricc could not compile selfhost.vatr"
[ -s "$C_BOOT" ] || fail "selfhost_bootstrap.c is empty"
pass "selfhost_bootstrap.c generated ($(wc -c <"$C_BOOT") bytes)"

# ---- Stage 6: THE FIXED POINT -- diff must be empty ----
echo "[6/7] Verifying FIXED POINT (mother C == bootstrap C)..."
if diff -q "$C_MOTHER" "$C_BOOT" >/dev/null 2>&1; then
  pass "FIXED POINT holds: selfhost_mother.c == selfhost_bootstrap.c"
else
  echo "--- diff (first 40 lines) ---" >&2
  diff "$C_MOTHER" "$C_BOOT" | head -40 >&2 || true
  fail "FIXED POINT BROKEN: mother and bootstrap selfhost.c differ. \
The change breaks self-hosting and MUST NOT be merged."
fi

# ---- Stage 7: bootstrap vatricc compiles + runs a smoke program ----
echo "[7/7] Smoke test: bootstrap vatricc compiles & runs a program..."
SMOKE_VATR="$WORK/smoke.vatr"
SMOKE_O="$WORK/smoke.o"
printf 'i32 main() { return 42; }\n' > "$SMOKE_VATR"
VATR_IN="$SMOKE_VATR" VATR_OUT="$SMOKE_O" "$BOOT" 2>/dev/null \
  || fail "bootstrap vatricc could not compile smoke program"
[ -s "$SMOKE_O" ] || fail "smoke .o is empty"
set +e
build/vatrvm "$SMOKE_O" >/dev/null 2>&1
RC=$?
set -e
[ "$RC" -eq 42 ] || fail "smoke program returned $RC, expected 42"
pass "smoke program returned 42"

echo
echo "======================================"
echo "  SELF-HOSTING FIXED POINT: INTACT"
echo "======================================"
exit 0
