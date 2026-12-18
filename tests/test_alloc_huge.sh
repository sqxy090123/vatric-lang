#!/bin/sh
# Batch 44: alloc_huge(n) -> mmap(MAP_HUGETLB) with normal-mmap fallback.
# Data correctness: the same write/read pattern through alloc_huge and through
# malloc must give the SAME checksum on native and C (whether huge pages are
# available or the fallback path is taken). The VM must reject alloc_huge with
# a clear "not supported" error.
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
ulimit -s 65536 2>/dev/null || true
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"; fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
build_native(){ VATR_TARGET=x86 VATR_IN="$1" VATR_OUT="$WORK/x.s" "$MOTHER" 2>/dev/null; as "$WORK/x.s" -o "$WORK/x.o" 2>/dev/null; gcc -no-pie -o "$2" "$WORK/x.o" 2>/dev/null; }
build_c(){ VATR_TARGET=c VATR_IN="$1" VATR_OUT="$WORK/x.c" "$MOTHER" 2>/dev/null; gcc -O2 -o "$2" "$WORK/x.c" 2>/dev/null; }
AH="$SRC_ROOT/tests/fixtures/alloc_huge.vatr"; ML="$SRC_ROOT/tests/fixtures/alloc_malloc.vatr"
build_native "$AH" "$WORK/ah_n"; r_ahn=$(run_rc "$WORK/ah_n")
build_native "$ML" "$WORK/ml_n"; r_mln=$(run_rc "$WORK/ml_n")
build_c "$AH" "$WORK/ah_c"; r_ahc=$(run_rc "$WORK/ah_c")
echo "alloc_huge native=$r_ahn ; malloc native=$r_mln ; alloc_huge C=$r_ahc"
[ "$r_ahn" = "$r_mln" ] || fail "alloc_huge native != malloc native ($r_ahn vs $r_mln)"
[ "$r_ahc" = "$r_mln" ] || fail "alloc_huge C != malloc native ($r_ahc vs $r_mln)"
# VM must reject alloc_huge with a clear message.
set +e
VATR_IN="$AH" VATR_OUT="$WORK/ah.vatbc" "$MOTHER" >"$WORK/vm.log" 2>&1
rcm=$?
set -e
[ "$rcm" -ne 0 ] || fail "VM accepted alloc_huge (should reject)"
grep -qi "not supported" "$WORK/vm.log" || fail "VM error not clear: $(cat "$WORK/vm.log")"
echo "PASS: alloc_huge (native==C==malloc; VM rejects with clear error)"
