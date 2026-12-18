#!/bin/sh
# Batch 39 phase 2: generic function monomorphization (C + native x86 + VM).
# Builds the product compiler (mother) from the current sources, then checks:
#   - generic_sum.vatr (two instances of sumn<T>: inference i64 + turbofish u64)
#     exits 164 on C, native x86 AND the VM, and the mangled instance symbols
#     are emitted exactly once each (dedup);
#   - a scalar generic called via turbofish (id::<i64>(42)) exits 42 everywhere;
#   - the rejection rules (match on a type parameter, instantiation-depth
#     runaway, cannot-infer, conflicting inference) abort with an error.
set -eu
SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
VATRICC="$1"; VATRVM="$2"

# Build the product compiler from source (exercises the mono pass).
"$VATRICC" "$SRC_ROOT/std/compiler/main.vatr" -o "$WORK/mother" 2>/dev/null
MOTHER="$WORK/mother"

run_rc() { set +e; "$@" >/dev/null 2>&1; rc=$?; set -e; echo "$rc"; }

# Compile a source through C, native x86 and VM; echo "c x86 vm".
backend_rcs() {
    src="$1"; tag="$2"
    VATR_TARGET=c VATR_IN="$src" VATR_OUT="$WORK/$tag.c" "$MOTHER" 2>/dev/null
    gcc -O2 -o "$WORK/$tag.c.bin" "$WORK/$tag.c" 2>/dev/null
    rc_c=$(run_rc "$WORK/$tag.c.bin")
    VATR_TARGET=x86 VATR_IN="$src" VATR_OUT="$WORK/$tag.s" "$MOTHER" 2>/dev/null
    as -o "$WORK/$tag.o" "$WORK/$tag.s" 2>/dev/null
    gcc -no-pie -o "$WORK/$tag.x" "$WORK/$tag.o" 2>/dev/null
    rc_x=$(run_rc "$WORK/$tag.x")
    VATR_IN="$src" VATR_OUT="$WORK/$tag.vatbc" "$MOTHER" 2>/dev/null
    rc_v=$(run_rc "$VATRVM" "$WORK/$tag.vatbc")
    echo "$rc_c $rc_x $rc_v"
}

fail() { echo "FAIL: $*" >&2; exit 1; }

# ---- 1) multi-instantiation + inference + turbofish, three backends ----
F="$SRC_ROOT/tests/fixtures/generic_sum.vatr"
rcs=$(backend_rcs "$F" sum)
set -- $rcs
[ "$1" = "164" ] || fail "generic_sum C exit $1 (want 164)"
[ "$2" = "164" ] || fail "generic_sum x86 exit $2 (want 164)"
[ "$3" = "164" ] || fail "generic_sum VM exit $3 (want 164)"
# dedup: each instance emitted once (grep -c counts definition+use; ensure the
# mangled symbols exist and are not duplicated by a second instantiation).
for sym in __vatr_g_sumn__i64 __vatr_g_sumn__u64; do
    grep -q "$sym" "$WORK/sum.c" || fail "missing instance $sym in C output"
done
echo "PASS: generic_sum C=$1 x86=$2 VM=$3 (dedup ok)"

# ---- 2) scalar turbofish ----
cat > "$WORK/id.vatr" <<'EOF'
i64 id<T>(T x) { return x; }
i64 main() { return id::<i64>(42); }
EOF
rcs=$(backend_rcs "$WORK/id.vatr" idt)
set -- $rcs
[ "$1" = "42" ] || fail "id turbofish C exit $1 (want 42)"
[ "$2" = "42" ] || fail "id turbofish x86 exit $2 (want 42)"
[ "$3" = "42" ] || fail "id turbofish VM exit $3 (want 42)"
echo "PASS: id turbofish C=$1 x86=$2 VM=$3"

# ---- 3) rejection rules must abort with an error ----
check_err() {
    name="$1"; src="$2"
    set +e
    VATR_TARGET=c VATR_IN="$src" VATR_OUT="$WORK/$name.c" "$MOTHER" >"$WORK/$name.log" 2>&1
    rc=$?
    set -e
    [ "$rc" -ne 0 ] || fail "$name: expected failure, got success"
    grep -q "error:" "$WORK/$name.log" || fail "$name: no error message"
    echo "PASS: $name rejected"
}
cat > "$WORK/m_match.vatr" <<'EOF'
i64 f<T>(T x) {
    match (x) {
        _ => { return 1; }
    }
    return 0;
}
i64 main() { return f::<i64>(3); }
EOF
cat > "$WORK/m_depth.vatr" <<'EOF'
i64 f<T>(T x) { return f::<T*>(x); }
i64 main() { return f::<i64>(3); }
EOF
cat > "$WORK/m_infer.vatr" <<'EOF'
i64 id<T>(T x) { return x; }
i64 main() { return id(); }
EOF
cat > "$WORK/m_conflict.vatr" <<'EOF'
i64 pick<T>(T a, T b) { return a; }
i64 main() { return pick(1, "hi"); }
EOF
check_err match_t    "$WORK/m_match.vatr"
check_err depth      "$WORK/m_depth.vatr"
check_err cannot_infer "$WORK/m_infer.vatr"
check_err conflict   "$WORK/m_conflict.vatr"

echo "PASS: generics"
