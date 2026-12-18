# Batch 42 findings: native x86 backend u64 multiply bug

## Summary
The **native x86 backend** computes the wrong **high 32 bits** of a 64-bit
`multiply + add` result for certain runtime operand values. Low 32 bits are
always correct; high 32 bits differ. The **C backend** (and a plain C
reference) are correct. The bug is in shared native codegen, so it affects
**both opt0 and opt3** identically.

## Impact
- `tests/bench42/{mem,cpu,mix}.vatr` compile fine but give a different checksum
  on native than on the C backend / C. Observed (seeds `0x12345678 / 0x9abcdef0
  / 0x0f1e2d3c`): mem C=34 vs native=147; cpu C=55 vs native=143; mix C=53 vs
  native=1. Each side is internally consistent across its own opt levels.
- Scope is native-only:
  - Vatric -> C backend (`VATR_TARGET=c`) == C reference (correct).
  - Vatric -> native x86 (`VATR_TARGET=x86`) is wrong, opt0 == opt3 (wrong).
  - Vatric -> VM: unrelated failure (`call to unknown function 4294967295`; the
    VM does not resolve the `strtoul` extern) — separate VM limitation.

## Reproduction (Vatric-internal; no C needed)
`tests/bench42/repro_native_mul.vatr` (N=4096, I=136). Same source, two
backends disagree:

```
M=mother; export VATR_S1=0x12345678 VATR_S2=0x9abcdef0 VATR_S3=0x0f1e2d3c
VATR_TARGET=x86 VATR_IN=repro_native_mul.vatr VATR_OUT=rn.s $M; as rn.s -o rn.o; gcc -no-pie -o rn rn.o
VATR_TARGET=c   VATR_IN=repro_native_mul.vatr VATR_OUT=rc.c $M; gcc -O2 -o rc rc.c
cmp <(./rn) <(./rc)   # => differ
```

First divergence is at loop iteration 136, buffer index 1939:
```
sp (LCG state)  = 00f809c6cbe81793     (both sides equal)
v0 = buf[1939]  = d1b654702f9e9b87     (both sides equal)
q  = v0^(v0>>17)= d1b63cab05a68c48
correct  q*M+sp = 9c53695c9d4023bb     (C backend / C)
native   q*M+sp = 6e88e95c9d4023bb     (M = 2685821657736338717 = 0x2545F4914F6CDD1D)
                                ^^^^ low 32 = 9d4023bb equal; high 32 wrong
```

## Analysis
- Only the multiply+add (`(v0^(v0>>17)) * 2685821657736338717 + state`) is
  affected; `sp`, `v0`, `q`, the shifts and the buffer fill are all correct.
- The error is high-32-only, low-32 exact — the classic signature of a 64x64
  multiply whose low half is right but whose high half / carry is wrong.
- It is **value-specific**: the same expression with literal-initialized
  operands is correct, and a loop-derived seed set that never hits the
  triggering operand values does not reproduce. So it is a runtime-path /
  register-allocation / carry-handling defect in the native multiply lowering,
  not a simple constant truncation (a plain `imul r64,r64,imm32` truncation was
  ruled out numerically).

## Status
Per Batch 42 protocol this is reported, not fixed here (no compiler changes
made). Likely a 64-bit multiply high-half/carry or register-aliasing bug in
`std/backend/x86_64.vatr`. Recommend fixing there before trusting native
numeric parity on 64-bit multiply-heavy code; the existing benchmark kernels
(sha/blake/aes/rsa) happen not to trigger it.
