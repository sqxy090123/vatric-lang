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
| 3 | VM: nested struct field assign/access wrong (`o.i=x; o.i.v` → 32 ≠ 42) | correctness | M | — | **VERIFIED FIXED** — fixed in Batch 75 (`aff58db`, struct-valued field copy); existing `nested_struct` CTest (native/C/VM == 141) guards it. Stale Batch 73 note. C-seed VM still lacks structs (see #13) |
| 4 | C-seed VM: `u64 >>` emitted arithmetic SHR (runtime USHR existed; self-hosted codegen already chose USHR) | correctness | S | — | **FIXED Batch 93** — `src/ir/vatr_bc.c` picks USHR for unsigned kinds (`test_ushr`) |
| 5 | `[byte;N]` small-element arrays unsupported on C backend (only 8-byte elems) | usability | M | — | **FIXED Batch 95** — C emits the real element type (uint8_t/int32_t) and C computes the stride (`test_byte_array`, C==x86). VM still rejects narrow arrays (see #14) |
| 6 | x86 member-call with >6 args unsupported (register path only) | usability | S | — | **FIXED Batch 95** — SysV stack-arg path mirrored from emit_x86_call (`test_member_call8`, C==x86==204) |
| 7 | VM backend gaps: `CALL_INDIRECT` (fn ptr), threads/`extern`, SHA-NI, argc/argv, pointer scaling | usability | L | — | **PARTIAL Batch 96** — fn ptr (`CALL_INDIRECT`) + argc/argv done (`test_vm_fnptr`); threads/SHA-NI still rejected by design; VM `byte**` element indexing broken (see #15) |
| 8 | VM local-slot number is u8 (≤255) → `[i64;256]` wraps and aliases locals | correctness (capacity) | M | — | **VERIFIED FIXED Batch 94** — bytecode is version 2 with u16 LOAD/STORE/ADDR slots (already landed); `[i64;256]` works, `test_vm_slots` (C/x86/VM == 106) |
| 9 | RA/register allocation for SHA software (currently ~3.8x C; the accumulator path). Linear-scan RA, pinning, and register-count expansion all lose; **memory-operand folding (Batch 100) closed most of the gap but not all**. | performance | L | — | **ACCEPT the accumulator as the shipped path.** Data (sha256d N=200k, checksum-correct): accumulator 400-415ms; Batch91 RA 516ms; 98a pin 539ms; 98b pool-12 518ms / +pin 506ms; **Batch 100 folding 433ms (hot-loop movs 496→357, below the accumulator's 474) = near-parity, ~7% slower**; folding+pin 438ms (pinning never helps — steals temp regs). Folding is the real lever (it fixed the "load every operand to a register" overhead); reaching/beating the accumulator still needs SSA + precise liveness + more, uncertain. Kept as opt-in `VATR_RA=1` near-parity foundation (default RA=0). |
| 10 | Multi-module build is a flat single-file merge (`selfhost_merge.py`); no incremental / per-object linking. Same-name generics across modules: mangled by bare name (`__vatr_g_<name>__<args>`), no module prefix. | usability | L | — | accept. Batch 75 already turns a cross-module generic-name collision into a **clear merge error** (not silent first-wins). True coexistence (`mod_a::foo<T>` and `mod_b::foo<T>`) needs module-qualified generic syntax at the call site — a language feature with no current syntax, so a mangling prefix alone cannot enable it. Real module system = ≥5 batches; not worth it for v1.x. |
| 11 | x86 scalar `f64`/`f32` unsupported (FloatLit/float arithmetic emit `unsupported expr`; `as f64` is a no-op). C+VM support floats | correctness/usability | L | — | fix only if a float workload is needed (would thread xmm through the accumulator backend) |
| 12 | C-seed front-end parser (`src/`) rejects `expr as ty` in declaration initialisers (`i32 x = a as i32;` → "expected semi, found kw_as"); the self-hosted parser accepts it | usability (C-seed only) | M | — | low priority; the self-hosted compiler is the shipped path |
| 13 | C-seed VM backend (`src/ir/vatr_bc.c`, `--backend=vm`) does not implement structs (`VM backend not supported yet (struct)`) or local arrays (`indexed store only on pointer`); only the self-hosted VM codegen does | usability (C-seed only) | M | — | low priority; the C-seed `--backend=vm` is a bootstrap path, not the shipped VM |
| 14 | Self-hosted VM backend (`std/codegen`) rejects narrow-element arrays (`[byte;N]`/`[u8;N]`). C and x86 support them (Batch 95). The VM's 8-byte slots would need per-element byte masking (u32-style machinery) to stay value-consistent | usability (VM) | M | — | fix if a byte-array workload must run on the VM; document + work in `u32` words meanwhile |
| 15 | VM `byte**` (pointer-to-pointer) element indexing loads the wrong size/stride: `expr_type(Index)` returns the base's type, so `pp[i][j]` derefs size 8 at a 1-byte element. C/x86 are correct. Blocks reading `argv[i][0]` on the VM (argc alone works) | correctness (VM) | M | — | fix VM `expr_type`/`stride_of_expr` for pointer-to-pointer element types |
| 16 | `u32` (and other narrow scalars) in heap arrays: x86/VM represent every scalar in an 8-byte slot (`x_stride(u32*)`=8) while C packs `u32` as 4 bytes. `malloc(n*4)` for a `u32*` array under-allocates on x86/VM and corrupts the heap | correctness (portability) | M | — | **ACCEPT (Batch 108)** — deliberate uniform 8-byte-slot design (VM: `codegen.vatr:456` "u32/i32 -> 8 bytes, one slot, masked i64"). Rule: size non-byte scalar heap arrays as `malloc(count*8)` (correct on all backends; C over-allocates harmlessly) and do NOT use `sizeof(u32)` (=4, value size) for heap sizing. Documented in README (类型) + scrypt; guarded by `test_u32_slot`. 方案 A (4-byte stride) rejected: needs VM sub-slot byte-packing (architectural, high risk) |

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
- #3/#8: both were recorded as open in the Batch 73 notes but were already
  fixed by Batch 94 — nested structs were fixed in Batch 75 (already guarded by
  the `nested_struct` CTest), and the bytecode was already version 2 (u16
  slots). No src/ change was needed; this batch only added the `vm_slots` guard
  for >255 slots. The genuine remaining gap is the C-seed `--backend=vm` path
  (#13: no structs / no local arrays).
