cmake_minimum_required(VERSION 3.16)
project(vatric_lang C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

# Locate LLVM (14-21) via llvm-config. Prefer the newest llvm-config-N on PATH;
# override with -DLLVM_CONFIG=/path/to/llvm-config-N (e.g. llvm-config-21).
if(NOT DEFINED LLVM_CONFIG)
    find_program(LLVM_CONFIG NAMES
        llvm-config-21 llvm-config-20 llvm-config-19 llvm-config-18
        llvm-config-17 llvm-config-16 llvm-config-15 llvm-config-14
        llvm-config)
endif()
if(NOT LLVM_CONFIG)
    message(FATAL_ERROR "No llvm-config found (need LLVM 14-21); install llvm-dev or pass -DLLVM_CONFIG=/path/to/llvm-config-N")
endif()
execute_process(COMMAND ${LLVM_CONFIG} --version
    OUTPUT_VARIABLE LLVM_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE)
message(STATUS "Vatric: using LLVM ${LLVM_VERSION} via ${LLVM_CONFIG}")
execute_process(COMMAND ${LLVM_CONFIG} --includedir
    OUTPUT_VARIABLE LLVM_INCLUDE_DIR OUTPUT_STRIP_TRAILING_WHITESPACE)
execute_process(COMMAND ${LLVM_CONFIG} --libs core
    OUTPUT_VARIABLE LLVM_LIBS OUTPUT_STRIP_TRAILING_WHITESPACE)
execute_process(COMMAND ${LLVM_CONFIG} --ldflags
    OUTPUT_VARIABLE LLVM_LDFLAGS OUTPUT_STRIP_TRAILING_WHITESPACE)

add_library(vatric_core STATIC
    src/util/vatr_arena.c
    src/util/vatr_error.c
    src/lexer/vatr_token.c
    src/lexer/vatr_lexer.c
    src/ast/vatr_ast.c
    src/parser/vatr_parser.c
    src/typecheck/vatr_type.c
    src/ir/vatr_hir.c
    src/ir/vatr_bc.c
    src/backend/vatr_codegen.c
    src/backend/vatr_cuda.c
    src/driver/vatr_module.c
)
target_include_directories(vatric_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include ${LLVM_INCLUDE_DIR})
target_compile_options(vatric_core PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(vatric_core PUBLIC ${LLVM_LIBS})
target_link_options(vatric_core PUBLIC ${LLVM_LDFLAGS})

add_executable(vatricc src/main.c)
target_link_libraries(vatricc PRIVATE vatric_core)
target_compile_options(vatricc PRIVATE -Wall -Wextra -Wpedantic)

add_executable(vatrvm src/vm/vatrvm.c)
target_link_libraries(vatrvm PRIVATE vatric_core)
target_compile_options(vatrvm PRIVATE -Wall -Wextra -Wpedantic)

enable_testing()
add_executable(test_lexer tests/test_lexer.c)
target_link_libraries(test_lexer PRIVATE vatric_core)
target_compile_options(test_lexer PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME test_lexer COMMAND test_lexer)

add_executable(test_parser tests/test_parser.c)
target_link_libraries(test_parser PRIVATE vatric_core)
target_compile_options(test_parser PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME test_parser COMMAND test_parser)

add_executable(test_typecheck tests/test_typecheck.c)
target_link_libraries(test_typecheck PRIVATE vatric_core)
target_compile_options(test_typecheck PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME test_typecheck COMMAND test_typecheck)

add_executable(test_e2e tests/test_e2e.c)
target_link_libraries(test_e2e PRIVATE vatric_core)
target_compile_options(test_e2e PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME test_e2e COMMAND test_e2e
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures
    ${CMAKE_CURRENT_SOURCE_DIR})

# Self-hosting subset demo (task 16 step 1): the Vatric-written compiler
# (vatc_vatr) compiles a real program and the result runs on the VM.
add_test(NAME selfhost_demo
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/selfhost_demo.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Five-path semantic-consistency: the same source must yield the same exit code
# via C (mother build), C (native build), native x86-64, the C-seed VM, and the
# self-hosted VM. Guards against any single backend disagreeing (the class of
# bug that broke the self-hosted VM / cemit paths).
add_test(NAME five_paths
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_five_paths.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Short-circuit semantics: `&&` / `||` must branch on the lhs and skip the rhs
# when it cannot change the result, on the native, C and VM backends. Guards the
# self-hosted VM, which used to compile `a && b` as `a >= b` (eager, wrong).
add_test(NAME shortcircuit
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_shortcircuit.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Member call syntax `o.field(args)` (indirect call of a fn field, incl. a
# nested member chain). Runs on native+C; the VM backend rejects it.
add_test(NAME fn_member
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fn_member.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 90 B3: the stack-slot IR emitter (VATR_RA=1) must match the accumulator
# emitter (VATR_RA unset) and C for the call-free SHA subset, and leave the
# SHA-256 digest unchanged (unsupported funcs fall back). Opt-in: VATR_RA off.
add_test(NAME ir_ra
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ir_ra.sh
    $<TARGET_FILE:vatricc>)

# Batch 90 B4: IR emitter local arrays + direct calls (sha256_compress canonical
# SHA-256("") vector + a non-inlined direct call). Opt-in: VATR_RA=1.
add_test(NAME ir_ra_arrays
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ir_ra_arrays.sh
    $<TARGET_FILE:vatricc>)

# Batch 92: native x86-64 pointer arithmetic scaling (p+i, i+p commutative,
# p-q element difference) must match C. Guards the int+ptr / ptr-ptr gaps.
add_test(NAME ptr_arith
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ptr_arith.sh
    $<TARGET_FILE:vatricc>)

# Batch 93 (#2): x86 `expr as ty` integer casts match C/VM.
add_test(NAME as_cast
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_as_cast.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 93 (#4): `u64 >> n` is a logical shift on all backends (incl. both VM paths).
add_test(NAME ushr
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ushr.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 94 (#8): the VM addresses >255 local slots (version-2 u16 operand).
add_test(NAME vm_slots
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vm_slots.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 105: `#unroll(N)` guarded unroll (remainder/break/continue) on C/x86/VM;
# the C bootstrap seed must reject the directive rather than miscompile it.
add_test(NAME unroll
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_unroll.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 106: pure-Vatric scrypt matches the RFC 7914 section-12 KAT on C/x86/VM.
add_test(NAME scrypt
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scrypt.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 107: IPv4/TCP socket primitives (connect/send/recv) on C/x86; VM rejects.
add_test(NAME net
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_net.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 108 (#16): portable idiom for non-byte scalar heap arrays (malloc count*8).
add_test(NAME u32_slot
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_u32_slot.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)
# Batch 109: stratum client (subscribe/authorize/notify JSON parse) on C/x86; VM rejects.
add_test(NAME stratum
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_stratum.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)
# Batch 112: RandomX-like random-instruction-set benchmark; Vatric == C (2 seeds).
add_test(NAME randomx
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_randomx.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)
# Batch 116: comparison-to-branch peephole fires (no setcc for a loop condition).
add_test(NAME cmp_branch
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cmp_branch.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)
# Batch 117: stdlib/sha256 auto-dispatch (SHA-NI vs software) parity + FIPS.
add_test(NAME sha256_dispatch
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sha256_dispatch.sh
    $<TARGET_FILE:vatricc>)
# Batch 118: mixed mining benchmark (randomx+sha256+blake2b+aes+4MiB) C==Vatric.
add_test(NAME mixed
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mixed.sh
    $<TARGET_FILE:vatricc>)

# Batch 95 (#5): [byte;N] small-element arrays on the C backend match x86.
add_test(NAME byte_array
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_byte_array.sh
    $<TARGET_FILE:vatricc>)

# Batch 95 (#6): x86 member/indirect call with >6 args matches C.
add_test(NAME member_call8
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_member_call8.sh
    $<TARGET_FILE:vatricc>)

# Batch 96: VM indirect calls (CALL_INDIRECT) + argc/argv match C/x86.
add_test(NAME vm_fnptr
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vm_fnptr.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# parallel_for (stdlib/parallel.vatr, pthreads): parallel checksum == serial.
add_test(NAME parallel_for
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_parallel.sh
    $<TARGET_FILE:vatricc>)

# parallel_for correctness under CPU-bound load (serial checksum == parallel).
add_test(NAME parallel_bench
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_parallel_bench.sh
    $<TARGET_FILE:vatricc>)

# parallel SHA-256d mining (serial checksum == parallel; native == C).
add_test(NAME parallel_sha256d
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_parallel_sha256d.sh
    $<TARGET_FILE:vatricc>)

# SHA-NI SHA-256d cross-validation (Vatric sw/ni == C sw/ni; serial==parallel).
add_test(NAME parallel_shani
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_parallel_shani.sh
    $<TARGET_FILE:vatricc>)

# miner_demo end-to-end (args + parallel SHA-NI + stats; native == C).
add_test(NAME miner_demo
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_miner_demo.sh
    $<TARGET_FILE:vatricc>)

# Batch 129: cpu_count() + parallel_for auto-thread selection (auto == serial).
add_test(NAME parallel_auto
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_parallel_auto.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 129: atomic_add/cas/xchg (semantics + race-free; VM rejects).
add_test(NAME atomic
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_atomic.sh
    $<TARGET_FILE:vatricc>)

# Batch 129: stdlib/mutex.vatr spinlock mutual exclusion (native == C).
add_test(NAME mutex
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mutex.sh
    $<TARGET_FILE:vatricc>)

# Batch 129: parallel_for_tid per-thread scratchpads (deterministic; native == C).
add_test(NAME mt_scratchpads
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mt_scratchpads.sh
    $<TARGET_FILE:vatricc>)

# Batch 133 (TECH_DEBT #17): u64 `/` and `%` are unsigned on C, x86 and VM.
add_test(NAME u64_div
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_u64_div.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 134: chained mixed benchmark (SHA-256/BLAKE2b/RSA, re-SHA'd; C==Vatric).
add_test(NAME mix_chain
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mix_chain.sh
    $<TARGET_FILE:vatricc>)

# Batch 138 (ra-unified): IR/RA path handles if/else (acc==RA==70, IR used).
add_test(NAME ir_if
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ir_if.sh
    $<TARGET_FILE:vatricc>)

# Top-level named constants (`const NAME = <expr>;`) on the self-hosted
# compiler: the value is inlined to an IntLit, so consts.vatr must exit 42 on
# the native, C and VM backends. (The LLVM seed only supports local `const`.)
add_test(NAME consts
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_consts.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Local array literal initialisation (`[T; N] name = { ... };`) on the
# self-hosted compiler: elements must read back correctly on native, C and VM.
add_test(NAME array_lit
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_array_lit.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Global variables (.data / .bss): a global counter + global array mutated in
# one function, read in another, must agree on native, C and VM (exit 48).
add_test(NAME globals
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_globals.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Memory-hard kernel (Scrypt ROMix-style): a 1 MB global scratchpad hammered by
# 10000 dependent random read-modify-write passes. All three backends must agree
# on the checksum (exit 96); the native wall-clock time is printed.
add_test(NAME memory_hard
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_memory_hard.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# RSA-style 2048-bit modpow (multiplication + carry chains): m^65537 mod n for a
# fixed 2048-bit odd modulus. Native, C, VM and the standalone naive C reference
# must all give the checksum 31 (== Python pow(m,65537,n) & 0xFF).
add_test(NAME rsa_bench
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rsa.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# BLAKE2b-256 compression (pure Vatric): digest of "abc" and "" must match
# Python hashlib on native, C and VM (exit 238).
add_test(NAME blake2b
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_blake2b.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# AES-128 (FIPS-197 vector) in pure Vatric: ciphertext checksum must match on
# native, C and VM (exit 29).
add_test(NAME aes
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_aes.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 34 S1 v4 SIMD (SSE2 + GCC vector extension): a 2-way BLAKE2b G using
# the v4 type + vadd4/vxor4/vrotr4/vload16/vstore16 must be bit-identical to a
# scalar G on the C and native x86 backends (nonzero, equal exit codes).
add_test(NAME v4
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_v4.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 39 phase 2: generic-function monomorphization. One template is
# instantiated twice (type inference from i64* + turbofish u64); both instances
# must be generated once and agree on the C, native x86 and VM backends. Also
# checks the rejection rules (match on T, depth runaway, cannot-infer,
# conflicting inference) abort with an error.
add_test(NAME generics
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_generics.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 40 phase A: generic structs. Pair<T,U>/Triple<T> instantiate as plain
# mangled structs (local field rw, by-value param+return, 24B sret) and agree on
# the C, native x86 and VM backends; a nested generic struct is rejected.
add_test(NAME generic_struct
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_generic_struct.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 71: generic fn returning a generic struct + `var` struct inference.
add_test(NAME generic_return
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_generic_return.sh
    $<TARGET_FILE:vatricc>)

# Batch 41: nested generic structs A<B<C>> (`>>` split from SHR in the parser's
# generic context) + a plain `x >> 2` regression; 42 on C/x86/VM.
add_test(NAME generic_nested
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_generic_nested.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 40 phase B: sizeof -- sizeof(type/struct-instance/variable) and generic
# sizeof(T) folded per instantiation; 42 on the C, native x86 and VM backends.
add_test(NAME sizeof
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sizeof.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 43: 64-bit arithmetic parity (u64 `>>` logical, multiply exact).
# native vs C backend vs a C twin, full 64-bit compare.
add_test(NAME u64_arith
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_u64_arith.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 42 kernels (mem/cpu/mix): checksum parity C vs Vatric native (no timing).
add_test(NAME bench42
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/bench42/run.sh check
    $<TARGET_FILE:vatricc>)

# Batch 44: prefetch(ptr,level) hint -- native prefetcht, C __builtin_prefetch,
# VM no-op; must not change semantics.
add_test(NAME prefetch
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_prefetch.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 44: alloc_huge(n) -> mmap(MAP_HUGETLB) with normal fallback. Data via
# alloc_huge must match malloc (native & C); the VM rejects with a clear error.
add_test(NAME alloc_huge
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_alloc_huge.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 45: cpu_has("aes"|"sha") feature detection (native CPUID vs C builtin
# agree; VM returns 0).
add_test(NAME cpu_has
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cpu_has.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 45 phase B: AES-NI intrinsics (aesenc/aesenclast/aeskeygenassist). The
# FIPS-197 AES-128 vector must match software AES and the known answer on both
# native x86 and C; the VM rejects the intrinsics by design.
add_test(NAME aes_ni
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_aes_ni.sh
    $<TARGET_FILE:vatricc>)

# Batch 45 phase D: AES-NI runtime fallback via cpu_has (if(cpu_has("aes")){AES-NI}
# else{software}); both ciphertexts agree, native + C return the FIPS-197 checksum.
add_test(NAME aes_fallback
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_aes_fallback.sh
    $<TARGET_FILE:vatricc>)

# Batch 47 task 1: SHA-NI (sha256rnds2). SHA-256(abc) via SHA-NI must equal the
# software implementation and the published digest on native + C; VM rejects.
add_test(NAME sha_ni
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sha_ni.sh
    $<TARGET_FILE:vatricc>)

# Batch 48 task 1: paddd / palignr / sha256msg1 / sha256msg2 intrinsics
# (paddd + palignr checked vs scalar references; msg1/msg2 exercised).
add_test(NAME vec48
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vec48.sh
    $<TARGET_FILE:vatricc>)

# Batch 49: v4 value assignment must copy all 16 bytes (native fix).
add_test(NAME v4_assign
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_v4_assign.sh
    $<TARGET_FILE:vatricc>)

# Batch 54: AES loop-carried xmm residency boundary -- a call-loop must disable
# residency (xmm caller-saved) so native == C.
add_test(NAME aes_loop_boundary
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_aes_loop_boundary.sh
    $<TARGET_FILE:vatricc>)

# Batch 56: umulhi/umullo (full 64x64->128 multiply) -- native emits mul/imul,
# halves match a bigint reference; VM rejects.
add_test(NAME umul
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_umul.sh
    $<TARGET_FILE:vatricc>)

# Batch 62: `pure` function CTFE -- pure+const calls folded at compile time.
add_test(NAME ctfe
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctfe.sh
    $<TARGET_FILE:vatricc>)

# Batch 63: -O4 iterative optimization (fixed-point loop, convergence protected).
add_test(NAME o4
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_o4.sh
    $<TARGET_FILE:vatricc>)

# Batch 65: `use "path";` module inclusion (AST-level merge in the driver).
add_test(NAME use
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_use.sh
    $<TARGET_FILE:vatricc>)

# Batch 66: concrete non-owning slices (stdlib/slice.vatr, via `use`).
add_test(NAME slice
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_slice.sh
    $<TARGET_FILE:vatricc>)

# Batch 67: string ops over SliceByte (stdlib/string.vatr, transitive `use`).
add_test(NAME string
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_string.sh
    $<TARGET_FILE:vatricc>)

# Batch 68: growable VecInt/VecByte (stdlib/vec.vatr).
add_test(NAME vec
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vec.sh
    $<TARGET_FILE:vatricc>)

# Batch 72: generic Slice<T> / Vec<T> (turbofish; coexists with concrete types).
add_test(NAME slice_generic
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_slice_generic.sh
    $<TARGET_FILE:vatricc>)
add_test(NAME vec_generic
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vec_generic.sh
    $<TARGET_FILE:vatricc>)

# Batch 74: main(argc,argv) on C+native.
add_test(NAME main_args
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_main_args.sh
    $<TARGET_FILE:vatricc>)

# Batch 75: VM nested struct-field copy fix.
add_test(NAME nested_struct
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_nested_struct.sh
    $<TARGET_FILE:vatricc>)

# Batch 75: duplicate generic template across modules -> compile error.
add_test(NAME dup_generic
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_dup_generic.sh
    $<TARGET_FILE:vatricc>)

# Batch 78: function values + indirect calls (fn).
add_test(NAME fn_indirect
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fn_indirect.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Batch 77: function-pointer TYPE declarations (parser T1).
add_test(NAME fn_type
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fn_type.sh
    $<TARGET_FILE:vatricc>)

# Batch 75: stdlib/args.vatr (native+C; VM has no argv).
add_test(NAME args
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_args.sh
    $<TARGET_FILE:vatricc>)

# Batch 73: use + generics boundary (generic fn/struct used across modules).
add_test(NAME use_generic
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_use_generic.sh
    $<TARGET_FILE:vatricc>)

# Batch 69: file IO (stdlib/file.vatr; native/C only -- VM has no filesystem).
add_test(NAME file
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_file.sh
    $<TARGET_FILE:vatricc>)

# Batch 38: opt3 regression for the cemit inline/enum-match type-loss bug
# (payload-less enum binding used as an inlined match scrutinee must lower to a
# value switch, not a bogus `.tag`).
add_test(NAME opt3_enum_match
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_opt3_enum_match.sh
    $<TARGET_FILE:vatricc>)

# Batch 38: opt3 (VATR_OPT=3) self-hosting fixed point -- C sh1==sh2 and native
# stage1==stage2==stage3. Guards the Batch 37 cemit fix against regression.
add_test(NAME opt3_bootstrap
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_opt3_bootstrap.sh
    $<TARGET_FILE:vatricc>)

# >6-argument SysV stack passing: a recursive 8-parameter function (7th/8th
# args on the stack) must yield 203 on native, C and VM.
add_test(NAME params8
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_params8.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# >255 local slots (u16 LOAD/STORE/ADDR): a local [i64;256] array followed by
# more locals must not alias on the VM; exit 4 on native, C and VM.
add_test(NAME slot256
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_slot256.sh
    $<TARGET_FILE:vatricc> $<TARGET_FILE:vatrvm>)

# Native x86-64 self-hosting fixed point: the native backend bootstraps
# independently (asm via as + gcc-as-linker, no C codegen). stage2.s == stage3.s
# byte-for-byte, and stage2 compiles the fixtures to the known results.
add_test(NAME native_bootstrap
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_native_bootstrap.sh)

