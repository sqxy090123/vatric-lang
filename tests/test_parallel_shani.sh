#!/bin/sh
# Batch 82: SHA-NI parallel SHA-256d cross-validation. Vatric software,
# Vatric SHA-NI, C software and C SHA-NI must all produce the same checksum;
# Vatric SHA-NI serial == parallel.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
M="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
rc(){ set +e; timeout 60 "$@" >/dev/null 2>&1; r=$?; set -e; echo "$r"; }
build_vx(){ VATR_TARGET=x86 VATR_IN="$1" VATR_OUT="$WORK/$2.s" "$M" 2>/dev/null; as "$WORK/$2.s" -o "$WORK/$2.o" 2>/dev/null; gcc -O3 -pthread -no-pie -o "$WORK/$2" "$WORK/$2.o" 2>/dev/null; }
build_vx "$SRC_ROOT/examples/parallel_sha256d.vatr" vsw
build_vx "$SRC_ROOT/examples/parallel_sha256d_shani.vatr" vni
gcc -O3 -pthread -o "$WORK/csw" "$SRC_ROOT/examples/parallel_sha256d.c" 2>/dev/null
gcc -O3 -march=native -pthread -o "$WORK/cni" "$SRC_ROOT/examples/parallel_sha256d_shani.c" 2>/dev/null
N=4000
vsw=$(rc "$WORK/vsw" s 1 $N); vni=$(rc "$WORK/vni" s 1 $N); vni2=$(rc "$WORK/vni" p 2 $N)
csw=$(rc "$WORK/csw" s 1 $N); cni=$(rc "$WORK/cni" s 1 $N)
echo "n=$N: vatric-sw=$vsw vatric-ni=$vni vatric-ni-p2=$vni2 C-sw=$csw C-ni=$cni"
[ "$vsw" -eq "$vni" ] || fail "Vatric software != SHA-NI ($vsw vs $vni)"
[ "$vni" -eq "$vni2" ] || fail "Vatric SHA-NI serial != parallel ($vni vs $vni2)"
[ "$vsw" -eq "$csw" ] || fail "Vatric != C software ($vsw vs $csw)"
[ "$vni" -eq "$cni" ] || fail "Vatric SHA-NI != C SHA-NI ($vni vs $cni)"
echo "PASS: SHA-NI SHA-256d all four variants agree; serial==parallel"
