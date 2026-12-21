#!/bin/sh
# Batch 90 B3: the stack-slot IR emitter (VATR_RA=1) must produce the SAME
# result as the accumulator emitter (VATR_RA unset) and the C backend, for the
# call-free SHA subset (scalars, while loop, i64*/u32* indexing, u32 wrapping),
# and must leave the real SHA-256 digest unchanged. VATR_RA=1 only routes
# IR-applicable functions through the new emitter; everything else (arrays,
# calls, structs) falls back, so the digest must be identical.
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
    src="$1"; ra="$2"
    if [ "$ra" = "1" ]; then
        VATR_RA=1 VATR_TARGET=x86 VATR_IN="$src" VATR_OUT="$WORK/x.s" "$MOTHER" 2>/dev/null
    else
        VATR_TARGET=x86 VATR_IN="$src" VATR_OUT="$WORK/x.s" "$MOTHER" 2>/dev/null
    fi
    as "$WORK/x.s" -o "$WORK/x.o" 2>/dev/null
    gcc -no-pie -o "$WORK/x" "$WORK/x.o" 2>/dev/null
    run_rc "$WORK/x"
}

# --- call-free index/u32/loop fixture ---
F="$SRC_ROOT/tests/fixtures/ir_ra.vatr"
r_off=$(x86_run "$F" 0)
r_on=$(x86_run "$F" 1)
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/f.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/fc" "$WORK/f.c" 2>/dev/null
rc=$(run_rc "$WORK/fc")
echo "ir_ra: off=$r_off on=$r_on C=$rc (expect 165)"
[ "$r_off" -eq 165 ] || fail "RA unset != 165 ($r_off)"
[ "$r_on" -eq 165 ] || fail "RA=1 != 165 ($r_on)"
[ "$rc" -eq 165 ] || fail "C != 165 ($rc)"

# --- real SHA-256: digest must be identical with and without VATR_RA ---
S="$SRC_ROOT/examples/sha256.vatr"
s_off=$(x86_run "$S" 0)
s_on=$(x86_run "$S" 1)
echo "sha256: off=$s_off on=$s_on (must match)"
[ "$s_off" -eq "$s_on" ] || fail "sha256 digest changed under VATR_RA=1 ($s_off vs $s_on)"

echo "PASS: IR emitter (VATR_RA=1) matches accumulator emitter and C; SHA unchanged"
