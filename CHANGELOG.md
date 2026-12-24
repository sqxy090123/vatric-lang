# Changelog

All notable milestones for Vatric, a self-hosting systems language for mining
workloads. Grouped by major phase; the internal dev log is the `## Batch N`
sections in `README.md` and `.monkeycode/MEMORY.md`.

## v1.1.0 — technical-debt clearance

Focused hardening: a `.monkeycode/docs/TECH_DEBT.md` register was created and
the correctness debts were cleared, plus a register-allocation investigation.

### Correctness fixes
- **x86 pointer arithmetic**: `int + ptr` (commutative) and `ptr - ptr`
  (element difference) now scale like C (Batch 92).
- **C-seed VM `u64 >>`**: emits the logical USHR for unsigned kinds (Batch 93).
- **x86 `as` casts**: integer casts (`i32/u32/u8/i64/u64`) implemented — used to
  emit garbage (Batch 93).
- Verified already-correct (stale notes): VM nested-struct field copy and the
  >255 local-slot limit (bytecode v2, u16 slots) (Batch 94).
- **`[byte;N]` on the C backend** and **x86 member/indirect call with >6 args**
  (Batch 95).
- **VM indirect calls** (`CALL_INDIRECT`, function-table-index fn values) and
  **argc/argv** to `main` (Batch 96).

### Performance
- **Memory-operand folding** in the opt-in RA emitter (`VATR_RA=1`): folds
  operands into x86 memory-operand forms and removes scratch round-trips.
  SHA hot-loop `mov`s drop 496→357 (below the accumulator's 474); sha256d
  N=200k 516ms→433ms (accumulator 400–415ms). Near-parity; the default
  accumulator path remains the shipped codegen (Batch 100).

### Accepted / documented (see TECH_DEBT.md)
- `#9` software-crypto RA: the accumulator is the shipped codegen; `VATR_RA=1`
  is an opt-in near-parity path. `#10` module system (flat merge; same-name
  generics across modules are a clear error). `#11` x86 scalar f64, `#12`
  C-seed `as` in declarators, `#13`/`#14`/`#15` VM backend gaps.

## v1.1.x — post-v1.1.0 hardening & mining runtime (Batches 101–129)

### Performance (opt-in / gated; default codegen unchanged unless noted)
- **cmp→branch peephole** (Batch 116): `cmp;setcc;movzx;test;jz` rewritten to
  `cmp;j<inv>` — randomx −13%, aes −9% (default path).
- **`cpu_has` cache + `stdlib/sha256.vatr`** (Batch 117): `.LVFEAT` table caches
  CPUID; SHA-256 auto-dispatches to SHA-NI (1.68x), `sha256_soft()` forces SW.
- **Multi-register expression eval** (Batches 124–128, `VATR_MULTIACC=1`):
  breaks the single-`rax` serialization by evaluating ADD/SUB/BITAND/BITOR/
  BITXOR trees into r10/r11/r8/r9. Scoped to deep call-free loops (depth≥6) so
  shallow/promotion-heavy loops keep loop promotion. SHA-256 −18%, randomx −6%;
  sum/aes/blake2b/scrypt/mixed no regression; **rsa +16% (known caveat, opt-in
  only; default MA=0 byte-identical)**. See TECH_DEBT.
- **Investigated & rejected** (documented, reverted): hot-loop invariant
  residency (Batch 120, +37%), instruction scheduling / reassociation
  (Batches 121–123, 0%), operand-stack expansion (Batch 125, 0% on SHA).

### Benchmarks
- **`tests/mixed_c.c` + `tests/mixed_vatric.vatr`** (Batch 118): randomx-like +
  SHA-256 + BLAKE2b + AES + 4 MiB scratchpad; C -O3 and Vatric native produce
  identical checksums for two seeds (CTest `mixed`).
- **`FEATURE_AUDIT.md`** (Batches 114–115): 18-feature audit matrix (effective /
  placebo / harmful) + feature admission rules (each new feature ships with a
  correctness AND activation test).

### Mining runtime (Batch 129)
- **`cpu_count()` builtin**: C/x86 `sysconf(_SC_NPROCESSORS_ONLN)`, VM=1;
  `parallel_for(threads<1, ...)` auto-selects it.
- **Atomic builtins** `atomic_add` / `atomic_cas` / `atomic_xchg` (i64*,
  seq_cst, return old value): C `__atomic_*`, x86 `lock xadd`/`xchg`/
  `lock cmpxchg`; the VM rejects them (single-threaded sandbox).
- **`stdlib/mutex.vatr`** spinlock (lock/unlock/trylock) built on the atomics.
- **`parallel_for_tid` + `examples/mt_scratchpads.vatr`**: each thread gets its
  tid and its own 2 MiB scratchpad via an `i64**` pointer array; deterministic.

### Known limitation carried forward
- Full GPR register allocation with coalescing (ROADMAP #1 / TECH_DEBT #9) —
  the accumulator is still the shipped codegen; `VATR_MULTIACC=1`/`VATR_RA=1`
  are opt-in. x86 unsigned `%`/`/` emit signed `cqo;idiv` (TECH_DEBT #17).

## v1.0.0 — self-hosting, mining-oriented (this release)

The compiler compiles itself (three independent bootstrap chains) and runs real
mining-style workloads on three backends (native x86-64, C, VM bytecode).

### Language
- Structs, enums with payloads, `match`, pointers/`&`/deref, arrays `[T;N]`.
- Generics: `fn name<T>(...)`, `Struct<T>`, monomorphization, `::<T>` turbofish.
- Modules: `use "path";` (AST-level include), `::` qualified paths.
- Native integer types `u32/i32/u64`, `f64` (bit-identical across backends),
  automatic u32 truncation.
- Control flow: `if/else`, `while`, `break/continue`, `const`, `extern`.
- `&&`/`||` short-circuit (strict 0/1) on all three backends.
- Function pointers: `fn(A,B)->R` types, function values, indirect calls,
  member-call syntax `o.field(args)`, fn params/struct fields, comparison.

### Backends
- **native x86-64**: direct machine code (binutils), SysV ABI, struct-by-value,
  sret, pointer-arithmetic scaling, SIMD (`v4`) + AES-NI/SHA-NI/SSSE3 intrinsics.
- **C** (gcc): full feature parity for programs the C target supports.
- **VM** bytecode interpreter: second backend; scalar 8-byte slots; precise
  heap/stack region checks. (No threads, function values, or SHA-NI.)

### Toolchain / self-hosting
- C fixed-point bootstrap (`scripts/test_bootstrap.sh`).
- Native three-stage bootstrap (`scripts/test_native_bootstrap.sh`).
- opt3 self-host (`scripts/test_opt3_bootstrap.sh`).
- `scripts/dev_relay.sh`: ~1s native fixed-point fast loop.

### Standard library (hand-written Vatric, `stdlib/`)
- `memory.vatr` (Arena), `slice.vatr` (SliceByte/SliceI64 + `Slice<T>`),
  `string.vatr`, `vec.vatr` (VecInt/VecByte + `Vec<T>`), `file.vatr`,
  `args.vatr`, `thread.vatr` (pthread), `parallel.vatr` (`parallel_for`).

### Crypto / mining kernels
- Pure-Vatric Blake2b, SHA-256, AES-128 round, RSA/umulhi; Scrypt-style
  memory-hard ROMix; SHA-NI and AES-NI intrinsic paths.
- Parallel SHA-256d (software + SHA-NI) and end-to-end `miner_demo`.

### Performance (2-core host, -O3, median)
- Parallel `parallel_for`: ~2x at 2 threads (2-core ceiling).
- SHA-256d (N=100k, p2): Vatric software 102ms, Vatric SHA-NI 68ms,
  C -O3 software 27ms (~2.5–3.8x gap; see ROADMAP — needs full GPR RA).

## Earlier phases (see README `## Batch` sections for detail)
- v0.1–v0.5: bootstrap → lexer → parser → codegen (LLVM seed).
- v1.x-native: native x86-64 backend, three-stage bootstrap, consistency.
- Batches 23–77: language features, crypto kernels, generics, modules, stdlib,
  function pointers, member calls, `&&`/`||` fix.
- Batches 80–82: `parallel_for` (pthreads), parallel SHA-256d, SHA-NI variant,
  `miner_demo`.
