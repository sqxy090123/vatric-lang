#!/usr/bin/env bash
# dev_relay.sh -- fast self-hosting iteration loop for the Vatric compiler.
#
# The CI gate (scripts/test_bootstrap.sh) is authoritative but slow (~2 min,
# dominated by gcc-compiling the 1.8 MB auto-generated C). This relay keeps a
# NATIVE self-hosted compiler (gen1) and re-verifies the native fixed point
# (stage2.s == stage3.s) in ~1-2 s, so day-to-day edits on std/ iterate fast.
#
# It does NOT replace the CI gate: an edit can be native-self-consistent yet
# wrong (vs the C reference). Always run test_bootstrap.sh + test_native_bootstrap.sh
# before merging. Relay boundary: if a std/ change introduces syntax the current
# gen1 cannot parse (or changes codegen so gen1/gen2 disagree), `step` fails and
# you must re-run `setup` (which rebuilds mother from the C seed).
#
#   scripts/dev_relay.sh setup        # C seed -> mother -> gen1  (~1 min, once)
#   scripts/dev_relay.sh step         # gen1 -> gen2 -> fixed point -> replace gen1 (~1-2 s)
#   scripts/dev_relay.sh step --check-only   # verify only, do not replace gen1
#   scripts/dev_relay.sh run FILE.vatr       # compile+run FILE with gen1 (ms)
#
# Re-run `setup` after: src/*.c changes (seed must be rebuilt), or any std/
# change that `step` rejects (new syntax / codegen change not yet converged).
set -euo pipefail
ulimit -s 65536 2>/dev/null || true

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
RELAY="$ROOT/build/relay"
GEN1="$RELAY/gen1"
SH="$RELAY/selfhost.vatr"

die() { echo "[relay] ERROR: $*" >&2; exit 1; }

gen_selfhost() {
    python3 std/compiler/selfhost_merge.py >/dev/null || die "selfhost_merge.py failed"
    cp std/compiler/selfhost.vatr "$SH"
}

# Compile $2 (.vatr) with compiler $1 -> writes "$3.s" AND links binary "$3"
# (the x86 target auto-runs as+gcc internally, naming the binary out_path-.s).
compile_native() {
    VATR_TARGET=x86 VATR_IN="$2" VATR_OUT="$3.s" "$1" >/dev/null 2>&1 || return 1
    [ -x "$3" ] || return 1
    return 0
}

ensure_seed() {
    if [ ! -x build/vatricc ]; then
        echo "[setup] building C seed (build/vatricc)..."
        cmake -S . -B build >/dev/null 2>&1 || die "cmake configure failed"
        cmake --build build --target vatricc >/dev/null 2>&1 || die "seed build failed"
    fi
}

do_setup() {
    mkdir -p "$RELAY"
    ensure_seed
    echo "[setup] C seed -> mother (slow, ~1 min)..."
    build/vatricc std/compiler/main.vatr -o "$RELAY/mother" 2>/dev/null || die "seed -> mother failed"
    gen_selfhost
    echo "[setup] mother -> gen1 (native selfhost)..."
    compile_native "$RELAY/mother" "$SH" "$GEN1" || die "mother cannot compile selfhost (seed/new-syntax mismatch)"
    echo "[setup] gen1 ready at $GEN1"
}

do_step() {
    local check_only="${1:-}"
    [ -x "$GEN1" ] || die "no gen1; run: scripts/dev_relay.sh setup"
    gen_selfhost
    echo "[step] gen1 -> gen2..."
    compile_native "$GEN1" "$SH" "$RELAY/s1" \
        || die "gen1 cannot compile current selfhost (new syntax?) -> run: scripts/dev_relay.sh setup"
    echo "[step] gen2 -> gen3 (fixed point)..."
    compile_native "$RELAY/s1" "$SH" "$RELAY/s2" \
        || die "gen2 failed to compile selfhost -> run: scripts/dev_relay.sh setup"
    if ! diff -q "$RELAY/s1.s" "$RELAY/s2.s" >/dev/null 2>&1; then
        die "NATIVE FIXED POINT BROKEN (s1.s != s2.s); not replacing gen1 -> run setup"
    fi
    echo "[step] native fixed point OK (s1.s == s2.s)"
    if [ "$check_only" = "--check-only" ]; then
        echo "[step] --check-only: gen1 NOT replaced"
        return 0
    fi
    # Smoke: gen2 must compile+run a trivial program with exit 42.
    printf 'i64 main() { return 42; }\n' > "$RELAY/smoke.vatr"
    compile_native "$RELAY/s1" "$RELAY/smoke.vatr" "$RELAY/smoke" || die "smoke compile failed; not replacing"
    set +e
    "$RELAY/smoke" >/dev/null 2>&1
    local sm=$?
    set -e
    [ "$sm" -eq 42 ] || die "smoke returned $sm (expected 42); not replacing"
    mkdir -p "$RELAY/backup"
    local ts; ts="$(date +%Y%m%d-%H%M%S)"
    cp "$GEN1" "$RELAY/backup/gen1-$ts"
    cp "$RELAY/s1" "$GEN1"
    echo "[step] replaced gen1 (backup: build/relay/backup/gen1-$ts)"
}

do_run() {
    local f="${1:-}"
    [ -n "$f" ] || die "usage: scripts/dev_relay.sh run FILE.vatr"
    [ -x "$GEN1" ] || die "no gen1; run: scripts/dev_relay.sh setup"
    compile_native "$GEN1" "$f" "$RELAY/run_bin" || die "compile failed: $f"
    set +e
    "$RELAY/run_bin"
    local rc=$?
    set -e
    echo "[run] exit=$rc"
}

case "${1:-}" in
    setup) do_setup ;;
    step)  shift; do_step "${1:-}" ;;
    run)   shift; do_run "${1:-}" ;;
    *) echo "usage: scripts/dev_relay.sh {setup | step [--check-only] | run FILE.vatr}"; exit 1 ;;
esac
