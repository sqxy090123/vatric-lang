#!/bin/sh
# Batch 40 phase A: generic structs (C + native x86 + VM).
# Builds the product compiler (mother) from source, then checks:
#   - generic_struct.vatr (Pair<T,U> / Triple<T> instances: local field rw,
#     by-value param+return, 24B sret) exits 42 on C, native x86 and the VM;
#   - the mangled instance symbols are emitted (no '#', legal C identifiers);
#   - a nested generic struct (Pair<i64, Pair<i64,byte>>) is rejected (phase A
#     defers nested `>>`, which lexes as SHR).
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
run_rc() { set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
fail() { echo "FAIL: $*" >&2; exit 1; }

F="$SRC_ROOT/tests/fixtures/generic_struct.vatr"
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/gs.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/gs.c.bin" "$WORK/gs.c" 2>/dev/null
rc_c=$(run_rc "$WORK/gs.c.bin")
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/gs.s" "$MOTHER" 2>/dev/null
as -o "$WORK/gs.o" "$WORK/gs.s" 2>/dev/null
gcc -no-pie -o "$WORK/gs.x" "$WORK/gs.o" 2>/dev/null
rc_x=$(run_rc "$WORK/gs.x")
VATR_IN="$F" VATR_OUT="$WORK/gs.vatbc" "$MOTHER" 2>/dev/null
rc_v=$(run_rc "$VATRVM" "$WORK/gs.vatbc")

[ "$rc_c" = "42" ] || fail "generic_struct C exit $rc_c (want 42)"
[ "$rc_x" = "42" ] || fail "generic_struct x86 exit $rc_x (want 42)"
[ "$rc_v" = "42" ] || fail "generic_struct VM exit $rc_v (want 42)"
echo "PASS: generic_struct C=$rc_c x86=$rc_x VM=$rc_v"

# mangled instances present in C output (legal identifiers, no '#')
for sym in __vatr_g_Pair__i64_byte __vatr_g_Pair__i64_i64 __vatr_g_Triple__i64; do
    grep -q "$sym" "$WORK/gs.c" || fail "missing instance $sym in C output"
done
if grep -q "__vatr_g_Pair__i64_byte.*#" "$WORK/gs.c"; then fail "illegal '#' in C symbol"; fi
echo "PASS: mangled struct instances emitted (no '#')"

# nested generic struct -> parse error (phase A limitation)
cat > "$WORK/nest.vatr" <<'EOF'
struct Pair<T, U> { T first; U second; }
i64 main() { Pair<i64, Pair<i64, byte>> p; return 0; }
EOF
set +e
VATR_TARGET=c VATR_IN="$WORK/nest.vatr" VATR_OUT="$WORK/nest.c" "$MOTHER" >"$WORK/nest.log" 2>&1
rcn=$?
set -e
[ "$rcn" -ne 0 ] || fail "nested generic struct: expected failure, got success"
echo "PASS: nested generic struct rejected"

echo "PASS: generic_struct"
