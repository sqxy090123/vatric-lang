# Batch 42/43: native x86 backend 64-bit bug — FIXED (Batch 43)

## Root cause (corrected)
It was **not** a multiply bug. The native x86 backend emitted **`sar` (arithmetic
shift)** for *every* `>>`, but Vatric's `>>` on an **unsigned** type (`u64`) must
be **logical (`shr`)** — which is exactly what the C backend emits for
`uint64_t`. For a `u64` value with the top bit set, `sar` fills with 1s and
`shr` with 0s, so the two disagree. The Batch-42 kernels shift high-bit values
(e.g. `v0 >> 17`, xorshift `x >> 7`) and feed the result into a multiply, which
turned the wrong high bits into an apparent "multiply high-half" error
(low 32 bits matched because the top bits only affect the high half).

Direct proof (`tests/../` shift test): `u64 0x8000000000000000 >> 4` →
C / Vatric-C-backend `0x0800…`, native (pre-fix) `0xF800…`. i64 `>>` stays
arithmetic (correct), so the crypto kernels (i64) were unaffected.

## Fix
`std/backend/x86_64.vatr`: `emit_x86_binop` / `emit_x86_binop_imm` take a
`u_shr` flag and emit **`shr` for unsigned lhs (u64/u32/u8/byte), `sar` for
signed**. The flag comes from `x_expr_unsigned(t, lhs)` (a small type oracle
built on the existing `x_type_of`, recursing through Binary lhs). This matches
the C backend's C semantics; i64 code (sha/blake/aes/rsa) still uses `sar`.

## Verification
- Repro (`repro_native_mul.vatr`, N=4096, I=136): native == C backend now.
- Batch 42 mem/cpu/mix: checksums all equal (C-O0/-O2/-O3 == Vatric opt0/opt3).
- 3 kernels (sha/blake/aes/rsa) unchanged; self-host C/native/opt3 fixed points
  INTACT; CTest green.

## Remaining (out of scope)
- **VM**: `src/vm/vatrvm.c:625` does `(int64_t)a >> (b&63)` — arithmetic — so
  VM also diverges from C/native on u64 `>>`. It is in `src/` (unmodifiable) and
  also lacks the `strtoul` extern, so the VM cannot run the bench42 programs.
  This is a separate pre-existing inconsistency, not fixed here.
- Regression tests added: `u64_arith` (native vs C backend vs C twin, full
  64-bit) and `bench42` (mem/cpu/mix checksum parity, no timing).
