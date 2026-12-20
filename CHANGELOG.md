# Changelog

All notable milestones for Vatric, a self-hosting systems language for mining
workloads. Grouped by major phase; the internal dev log is the `## Batch N`
sections in `README.md` and `.monkeycode/MEMORY.md`.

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
