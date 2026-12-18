# Batch 42/43 results: C vs Vatric (mem / cpu / mix) — after the u64-shift fix

Seeds passed at runtime via `VATR_S1=0x12345678 VATR_S2=0x9abcdef0
VATR_S3=0x0f1e2d3c` (both sides use getenv+strtoul). Timings: median of 9
wall-clock runs, same machine, native x86 vs gcc. `mother` = C-seed-built
product compiler (== boot2 fixed point). Measured after the Batch 43 native
`>>` fix (see BUGS42.md).

## Timing matrix (ms)
| algo | C -O0 | C -O2 | C -O3 | Vatric opt0 | Vatric opt3 |
|------|------:|------:|------:|------------:|------------:|
| mem  | 77.6 | 76.0 | 75.7 | 74.3 | 74.9 |
| cpu  | 348.4 | 175.0 | 175.0 | 175.1 | 175.8 |
| mix  | 58.8 | 30.5 | 30.9 | 31.2 | 31.0 |

## Checksums (exit = u64 & 0xFF) — ALL CONSISTENT now
| algo | C-O0 | C-O2 | C-O3 | Vatric opt0 | opt3 |
|------|----:|----:|----:|----:|----:|
| mem | 34 | 34 | 34 | 34 | 34 |
| cpu | 55 | 55 | 55 | 55 | 55 |
| mix | 53 | 53 | 53 | 53 | 53 |

(Vatric C-backend also 34/55/53 == C. The VM is excluded: its SHR is arithmetic
in src/vm and it lacks the strtoul extern — separate pre-existing issue.)

## Performance observations
- **Vatric native ≈ gcc -O2** on all three workloads (mem 74.3 vs 76.0 — Vatric
  slightly faster; cpu 175.1 vs 175.0; mix 31.2 vs 30.5 ms), ~2x faster than
  C -O0. Vatric opt3 ≈ opt0 (these tight loops don't benefit from opt3).
- The fix (sar→shr for u64) is the same instruction count, so timings are
  unchanged vs the pre-fix run (within noise; mem even a hair faster).

## Conclusion
The native 64-bit bug is fixed (it was the unsigned right-shift, not the
multiply). With checksums now identical, the claim "**Vatric native reaches
gcc -O2 on these arithmetic + random-memory mining-style loads**" is credible:
memory-bound slightly ahead, CPU/mixed on par.
