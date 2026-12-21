#!/bin/sh
# Batch 90 B4: the IR emitter now handles LOCAL ARRAYS ([u32;N]) and DIRECT
# CALLS. sha256_compress (local array W[64] + rotr calls + bitnot) must go
# through the IR emitter and produce the canonical SHA-256("") first state word
# (0xe3b0c442 -> low byte 66), identical to the accumulator emitter. A direct
# call (caller -> helper, a non-inlined loop callee) must also be correct.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
x86_run(){ # <src> <ra>
    if [ "$2" = "1" ]; then
        VATR_RA=1 VATR_TARGET=x86 VATR_IN="$1" VATR_OUT="$WORK/x.s" "$MOTHER" 2>/dev/null
    else
        VATR_TARGET=x86 VATR_IN="$1" VATR_OUT="$WORK/x.s" "$MOTHER" 2>/dev/null
    fi
    as "$WORK/x.s" -o "$WORK/x.o" 2>/dev/null
    gcc -no-pie -o "$WORK/x" "$WORK/x.o" 2>/dev/null
    run_rc "$WORK/x"
}

# --- local array + calls + bitnot: sha256_compress canonical vector ---
FC="$SRC_ROOT/tests/fixtures/ir_ra_compress.vatr"
c_off=$(x86_run "$FC" 0)
c_on=$(x86_run "$FC" 1)
echo "compress: RA0=$c_off RA1=$c_on (expect 66 = SHA-256(\"\")[0] low byte)"
[ "$c_off" -eq 66 ] || fail "sha256_compress RA0 != 66 ($c_off)"
[ "$c_on" -eq 66 ] || fail "sha256_compress RA1 != 66 ($c_on)"

# --- direct call: caller -> helper (loop callee, not inlined) ---
FD="$SRC_ROOT/tests/fixtures/ir_ra_call.vatr"
d_off=$(x86_run "$FD" 0)
d_on=$(x86_run "$FD" 1)
VATR_TARGET=c VATR_IN="$FD" VATR_OUT="$WORK/d.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/dc" "$WORK/d.c" 2>/dev/null
dc=$(run_rc "$WORK/dc")
echo "call: RA0=$d_off RA1=$d_on C=$dc (expect 25)"
[ "$d_off" -eq 25 ] || fail "direct call RA0 != 25 ($d_off)"
[ "$d_on" -eq 25 ] || fail "direct call RA1 != 25 ($d_on)"
[ "$dc" -eq 25 ] || fail "direct call C != 25 ($dc)"

echo "PASS: IR emitter handles local arrays + direct calls (+ bitnot) correctly"
