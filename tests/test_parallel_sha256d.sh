#!/bin/sh
# Batch 81: parallel SHA-256d mining. Serial and parallel must produce the same
# checksum (exit code) on native and C. VM rejects (fn values / threads).
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; F="$SRC_ROOT/examples/parallel_sha256d.vatr"
fail(){ echo "FAIL: $*" >&2; exit 1; }
rc(){ set +e; timeout 60 "$@" >/dev/null 2>&1; r=$?; set -e; echo "$r"; }
VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/n.s" "$MOTHER" 2>/dev/null
as "$WORK/n.s" -o "$WORK/n.o" 2>/dev/null; gcc -O2 -no-pie -o "$WORK/n" "$WORK/n.o" 2>/dev/null
s=$(rc "$WORK/n" s 1 4000); p2=$(rc "$WORK/n" p 2 4000); p4=$(rc "$WORK/n" p 4 4000)
echo "sha256d n=4000: native serial=$s p2=$p2 p4=$p4"
[ "$s" -eq "$p2" ] || fail "native serial != p2 ($s vs $p2)"
[ "$s" -eq "$p4" ] || fail "native serial != p4 ($s vs $p4)"
VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/c.c" "$MOTHER" 2>/dev/null
gcc -O2 -o "$WORK/c" "$WORK/c.c" 2>/dev/null
cs=$(rc "$WORK/c" s 1 4000); cp2=$(rc "$WORK/c" p 2 4000)
echo "sha256d n=4000: C serial=$cs p2=$cp2"
[ "$cs" -eq "$cp2" ] || fail "C serial != p2 ($cs vs $cp2)"
[ "$s" -eq "$cs" ] || fail "native != C checksum ($s vs $cs)"
# Batch 96: fn values now compile on the VM (CALL_INDIRECT); the VM still does
# not run pthreads, so the VM path is not executed here.
set +e; VATR_IN="$F" VATR_OUT="$WORK/vm.vatbc" "$MOTHER" >/dev/null 2>&1; vrc=$?; set -e
[ "$vrc" -eq 0 ] || fail "VM compile failed (fn values should now compile on the VM)"
echo "PASS: parallel SHA-256d (serial==parallel; native==C; VM compiles fn ptr)"
