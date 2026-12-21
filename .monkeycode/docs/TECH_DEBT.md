# Technical Debt Register

Living inventory of known defects and gaps. Started Batch 92. Rule: stop
"known and left in place" — every known issue is logged here with impact, cost,
blocking status and a disposition (fix / accept / delete).

- Impact: correctness / performance / usability
- Cost: S / M / L
- Disposition: fix (scheduled) / accept (by design or policy) / delete (obsolete)

Priority = ROI; silent-wrong-result correctness bugs first, then usability,
then performance. Items blocked by the "don't touch `src/`" policy are marked
`blocked:src`.

## Register (priority order)

| # | Item | Impact | Cost | Blocks | Status / Disposition |
|---|------|--------|------|--------|----------------------|
| 1 | x86 pointer arithmetic: `int + ptr` (commutative) and `ptr - ptr` (element difference) were not scaled | correctness (silent miscompile) | M | — | **FIXED Batch 92** — `test_ptr_arith`; VM variant still open (see #7) |
| 2 | x86 `expr as ty` cast unsupported (emits `unsupported expr` → garbage/0); C+VM support it | correctness | M | — | **FIXED Batch 93** — integer/pointer casts (`x_emit_as`, `test_as_cast`); f64-as deferred (see #11) |
| 3 | VM: nested struct field assign/access wrong (`o.i=x; o.i.v` → 32 ≠ 42) | correctness | M | blocked:src | accept until `src/` policy lifts |
| 4 | C-seed VM: `u64 >>` emitted arithmetic SHR (runtime USHR existed; self-hosted codegen already chose USHR) | correctness | S | — | **FIXED Batch 93** — `src/ir/vatr_bc.c` picks USHR for unsigned kinds (`test_ushr`) |
| 5 | `[byte;N]` small-element arrays unsupported on C backend (only 8-byte elems) | usability | M | — | fix when a byte-array workload appears |
| 6 | x86 member-call with >6 args unsupported (register path only) | usability | S | — | fix (edge; low demand) |
| 7 | VM backend gaps: `CALL_INDIRECT` (fn ptr), threads/`extern`, SHA-NI, argc/argv, pointer scaling | usability | L | blocked:src | accept; requires `src/vm/vatrvm.c` changes |
| 8 | VM local-slot number is u8 (≤255) → `[i64;256]` wraps and aliases locals | correctness (capacity) | M | blocked:src | accept; workaround = global arrays / direct assigns |
| 9 | Linear-scan RA (Batch 91, `VATR_RA=1`) is correct but ~30% SLOWER than the accumulator for SHA (heavy spills; memory-resident vars beat a 11-reg pool) | performance | L | — | accept for now; opt-in only, default path unchanged. Revisit only for register-hungry crypto (Scrypt/RandomX) with a smarter allocator |
| 10 | Multi-module build is a flat single-file merge (`selfhost_merge.py`); no incremental / per-object linking | usability | L | — | accept for now |
| 11 | x86 scalar `f64`/`f32` unsupported (FloatLit/float arithmetic emit `unsupported expr`; `as f64` is a no-op). C+VM support floats | correctness/usability | L | — | fix only if a float workload is needed (would thread xmm through the accumulator backend) |
| 12 | C-seed front-end parser (`src/`) rejects `expr as ty` in declaration initialisers (`i32 x = a as i32;` → "expected semi, found kw_as"); the self-hosted parser accepts it | usability (C-seed only) | M | — | low priority; the self-hosted compiler is the shipped path |

## Notes

- #1 root cause: the Batch 70 scaling block only handled `lhs` being a pointer.
  Batch 92 extended it to `int + ptr` (scale lhs) and `ptr - ptr` (`sub` then
  `idiv` by stride), reusing `x_type_of` / `x_elem_ty` / `x_sizeof`.
- #9 measurement: sha256d serial N=200k, accumulator 396–420 ms vs RA 521–552 ms;
  hot-loop memory ops 22 vs 58. The accumulator's depth-first expression
  evaluation keeps a tiny working set; a global allocator spills more.
- #4: the VM runtime already had USHR (0x3D, logical) and the self-hosted
  `std/codegen` already picked it by type; only the C-seed `src/ir/vatr_bc.c`
  always emitted SHR. Fix = choose USHR when `is_unsigned_kind(lhs)`.
- #2: `as` targets are restricted to i64/i32/u64/u32/u8/f64 (parser message).
  x86 `x_emit_as` truncates+extends rax per target width/signedness
  (u8→movzx al, i32→movsxd, u32→mov eax,eax, 64-bit/pointer→no-op).
