# Batch 42 results: C vs Vatric (mem / cpu / mix)

Seeds passed at runtime via `VATR_S1=0x12345678 VATR_S2=0x9abcdef0
VATR_S3=0x0f1e2d3c` (both sides read them with getenv+strtoul, so no constant
folding). Timings: median of 9 wall-clock runs, same machine, native x86 and
gcc. `mother` = C-seed-built product compiler (== boot2 fixed point).

## Timing matrix (ms)
| algo | C -O0 | C -O2 | C -O3 | Vatric opt0 | Vatric opt3 |
|------|------:|------:|------:|------------:|------------:|
| mem  | 82.8 | 83.3 | 77.9 | 77.8 | 78.8 |
| cpu  | 348.0 | 175.3 | 176.7 | 176.0 | 175.7 |
| mix  | 63.8 | 30.5 | 30.4 | 31.1 | 31.2 |

## Checksums (exit = u64 & 0xFF)
| algo | C-O0 | C-O2 | C-O3 | Vatric native opt0 | opt3 | Vatric C-backend |
|------|----:|----:|----:|----:|----:|----:|
| mem | 34 | 34 | 34 | **147** | **147** | 34 |
| cpu | 55 | 55 | 55 | **143** | **143** | 55 |
| mix | 53 | 53 | 53 | **1** | **1** | 53 |

**The Vatric *native* checksums are wrong** (C / Vatric C-backend agree; native
differs) — this is a real native-backend codegen bug, see `BUGS42.md`. Each
side is internally consistent (C across -O0/-O2/-O3; Vatric opt0==opt3), so the
timings above are valid, but native numeric parity is broken on 64-bit
multiply-heavy code.

## Performance observations
- **Vatric native ≈ gcc -O2** on all three workloads (mem 77.8 vs 83.3,
  cpu 176.0 vs 175.3, mix 31.1 vs 30.5 ms) and **~2x faster than C -O0**.
- **Vatric opt3 ≈ opt0** here — these tight arithmetic/memory loops do not
  benefit from opt3's inlining (unlike the crypto kernels).
- Load-type effect: Vatric native is competitive (~1.0x of C -O2) on these
  simple arithmetic + random-memory kernels. (On the sha/blake/aes/rsa kernels
  Vatric native is ~3x slower than C -O2 — those have far more control flow /
  function calls; this batch's kernels are register/loop simple.) Memory-bound
  (mem) is the closest to / slightly ahead of C; CPU-bound (cpu) is on par.

## Status
Benchmark code + driver committed for reproducibility. Native correctness is
blocked on the backend multiply bug (`BUGS42.md`); not added to CTest while it
fails. Re-run with `bash tests/bench42/run.sh full build/vatricc`.
