#!/bin/sh
# Batch 109: minimal stratum client (subscribe -> authorize -> mining.notify
# parse) against a mock pool. The mock sends three newline-terminated JSON-RPC
# messages; the client extracts extranonce1 (result[2]), the authorized flag,
# and the job id (params[0]), returning a checksum = 189 on C and x86-64. The VM
# has no network sandbox and must reject the program.
ulimit -s 65536 2>/dev/null || true
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"
fail(){ echo "FAIL: $*" >&2; exit 1; }
run_rc(){ set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }
F="$SRC_ROOT/examples/stratum_client.vatr"
PORT=34581

python3 -c "
import socket,time
s=socket.socket(); s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
s.bind(('127.0.0.1',$PORT)); s.listen(4)
for _ in range(2):
    c,_=s.accept()
    c.sendall(b'{\"id\":1,\"result\":[[\"a\",\"b\"],[\"c\",\"d\"],\"ENONCE1\"],\"error\":null}\n')
    c.sendall(b'{\"id\":2,\"result\":true,\"error\":null}\n')
    c.sendall(b'{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"jobABC\",\"P\",\"C1\",\"C2\",[],\"20000000\",\"1a2b3c4d\",\"5f5e5d5c\",true]}\n')
    time.sleep(0.3); c.close()
s.close()
" &
SRV=$!
sleep 1

VATR_TARGET=c VATR_IN="$F" VATR_OUT="$WORK/s.c" "$MOTHER" 2>/dev/null
gcc -w -o "$WORK/sc" "$WORK/s.c" 2>/dev/null
rc=$(run_rc "$WORK/sc" $PORT)

VATR_TARGET=x86 VATR_IN="$F" VATR_OUT="$WORK/s.s" "$MOTHER" 2>/dev/null
as "$WORK/s.s" -o "$WORK/s.o" 2>/dev/null
gcc -no-pie -o "$WORK/sx" "$WORK/s.o" 2>/dev/null
rx=$(run_rc "$WORK/sx" $PORT)

set +e
VATR_IN="$F" VATR_OUT="$WORK/s.vatbc" "$MOTHER" 2>/dev/null
crc=$?
set -e
rvm=$crc
if [ "$crc" -eq 0 ]; then rvm=$(run_rc "$VATRVM" "$WORK/s.vatbc"); fi

kill "$SRV" 2>/dev/null || true
wait "$SRV" 2>/dev/null || true

echo "stratum: C=$rc x86=$rx vm-rc=$rvm (expect 189/189, vm!=0)"
[ "$rc" -eq 189 ] || fail "C stratum != 189 ($rc)"
[ "$rx" -eq 189 ] || fail "x86 stratum != 189 ($rx)"
[ "$rvm" -ne 0 ] || fail "VM did not reject the stratum client"
echo "PASS: stratum subscribe/authorize/notify parse works on C/x86; VM rejects"
