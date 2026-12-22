#!/bin/sh
# Batch 107: minimal IPv4/TCP socket primitives (stdlib/net.vatr).
# A Python server on 127.0.0.1:<port> replies "PONG" to each connection; the
# demo (examples/stratum_demo.vatr) connects, sends "hello\n", reads the reply
# and returns its first byte ('P' = 0x50 = 80) as the exit code. Verified on
# C and x86-64. The VM has no network sandbox and must reject the program.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
F="$SRC_ROOT/examples/stratum_demo.vatr"
PORT=34567

python3 -c "
import socket
s=socket.socket(); s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
s.bind(('127.0.0.1',$PORT)); s.listen(4)
for _ in range(2):
    c,_=s.accept(); c.recv(64); c.sendall(b'PONG'); c.close()
s.close()
" &
SRV=$!
sleep 1

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/d.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/dc" "$WORK/d.c" 2>/dev/null
rc=$(run_rc "$WORK/dc" $PORT)

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/d.s" "$MOTHER" 2>/dev/null
as "$WORK/d.s" -o "$WORK/d.o" 2>/dev/null
gcc -no-pie -o "$WORK/dx" "$WORK/d.o" 2>/dev/null
rx=$(run_rc "$WORK/dx" $PORT)

# VM: must reject (nonzero exit) -- network externs are outside its sandbox.
VATR_IN="$F" VATR_OUT="$WORK/d.vatbc" "$MOTHER" 2>/dev/null
rvm=$(run_rc "$VATRVM" "$WORK/d.vatbc")

kill "$SRV" 2>/dev/null || true
wait "$SRV" 2>/dev/null || true

echo "net: C=$rc x86=$rx vm-rc=$rvm (expect 80/80, vm!=0)"
[ "$rc" -eq 80 ] || fail "C demo != 80 ($rc)"
[ "$rx" -eq 80 ] || fail "x86 demo != 80 ($rx)"
[ "$rvm" -ne 0 ] || fail "VM did not reject the network program"
echo "PASS: TCP connect/send/recv works on C/x86; VM rejects it"
