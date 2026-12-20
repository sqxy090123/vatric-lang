# Roadmap

## Done (v1.0.0)
- Self-hosting on three bootstrap chains (C fixed-point, native 3-stage, opt3).
- Native x86-64, C, and VM backends; generics; modules; function pointers;
  member calls; `parallel_for`; SHA-NI/AES-NI/SSSE3 intrinsics.

## Planned / known gaps
1. **Full GPR register allocation (with copy coalescing).** The single biggest
   quality gap. Analysis (Batch 83): the SHA-256 round loop is 55% redundant
   `mov reg,reg` + 12% spills; C -O3 keeps everything in 16 GPRs. A real
   linear-scan RA + coalescing (needs an IR) is estimated ~2x on crypto,
   closing the software-SHA gap from ~3.8x to ~1.8x of C. Estimated 3–5 batches,
   high risk to the bootstrap (rewrites expression codegen). **Worth doing when
   the target is Scrypt/proof-of-work parity with optimized C; not required for
   v1.0.**
2. **VM backend completeness.** Needs `CALL_INDIRECT` (function pointers),
   thread/`extern` support, and SHA-NI — all require changes in `src/vm/vatrvm.c`
   (out of the "don't touch src/" policy so far).
3. **`[byte;N]` small-element arrays** on the C backend (currently only 8-byte
   elements; work in `u32` words for hashing).
4. **Member-call with >6 args** on x86 (register-path only).
5. **SSSE3/SIMD breadth**, more stdlib, and additional mining kernels
   (Scrypt, RandomX).

## When to invest in full RA
If a future workload is register-hungry crypto (Scrypt/Argon2/RandomX) and must
match optimized C, do path B (IR + linear-scan RA + coalescing). For scalar /
I-O / parallel-map workloads, the current codegen is adequate.
