# User Instruction Memory

This file records user instructions, preferences, and project knowledge for
future interactions.

## Format

### User Instruction Entry
[User Instruction Summary]
- Date: [YYYY-MM-DD]
- Context: [scenario]
- Instructions:
  - [content]

### Project Knowledge Entry
[Project Knowledge Summary]
- Date: [YYYY-MM-DD]
- Context: Discovered/decided during [task]
- Category: [Operations|Build|Workflow|Architecture]
- Instructions:
  - [content]

## Entries

[Project Knowledge Summary]
- Date: 2026-12-02
- Context: Task 16+ true self-hosting roadmap (Rust-style Stage 0/1/2)
- Category: Architecture
- Instructions:
  - Goal: Vatric compiler (written in Vatric) compiles itself, dual backend.
  - Subtasks: A=Scope-Stack symbol table (shadowing + type info); B=pointer
    arithmetic p[i]/p+i with type-based stride; C=VM enum/match codegen;
    D=VM file-IO natives (DEFERRED, see below); E=C-Target generator
    (--target=c emits .c, gcc to native).
  - APPROVED: skip subtask D for now. C-Target path uses gcc's libc for file
    IO, so the Stage 1/2 self-host loop does NOT need VM IO natives. D is a
    future optional enhancement (only needed if VM programs themselves must
    read/write files).
  - APPROVED: target selection via env var VATR_TARGET=vm|c (Vatric main has
    no argv). `--target` is external script sugar.
  - Stage 0: C vatricc compiles std/compiler/main.vatr -> vatc_vatr.
  - Stage 1: vatc_vatr compiles its OWN source --target=c -> compiler2.c ->
    gcc -> compiler2_elf (native, full libc). [Optional VM: -> compiler2.vatbc.]
  - Stage 2: compiler2_elf (and compiler2.vatbc) compile a fresh test program
    via both targets; assert identical exit codes.
  - C-Target module layout: std/cemit/cemit.vatr walks the shared AST and
    emits C; std/compiler/main.vatr dispatches on VATR_TARGET.
  - C mapping: i64->int64_t, u64->uint64_t, byte*->char*, struct direct,
    base->field -> base->field (C arrow), enum -> tagged struct + union,
    match -> switch on tag, extern -> #include + direct call.
  - Verification regression tests live in tests/selfhost_demo.sh (CTest
    selfhost_demo): subset demo exit 202, pointer layer exit 7, struct+malloc
    exit 7.

[Project Knowledge Summary]
- Date: 2026-12-02
- Context: Vatric compiler architecture / debugging
- Category: Build & Troubleshooting
- Instructions:
  - Build: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j$(nproc)`.
  - Tests: `ctest --test-dir build` (5 tests: lexer, parser, typecheck, e2e,
    selfhost_demo). e2e needs 4 args: vatricc vatrvm fixtures-dir source-root.
  - Mother compiler: `./build/vatricc std/compiler/main.vatr -o vatc_vatr`.
    Run: `VATR_IN=in.vatr VATR_OUT=out.vatbc ./vatc_vatr`.
  - VM exit code is masked to 8 bits: `return (int)(ret & 0xFF)` -- design
    programs to return values < 256.
  - VM natives registered: only print(0)/puts(1)/malloc(2)/free(3). No
    getenv/fopen/fread/fwrite/fclose yet.
  - Vatric type system is strict, no casts, no implicit widening; u64*u8 is a
    type error (use literal 8 not ptr_size() for strides). No argv in main.
  - Commit + push after each milestone; master tracks origin/master.

[Project Knowledge Summary]
- Date: 2026-12-02
- Context: Task 16 true self-hosting, Stage 1 (C-Target). Debugging why
  selfhost.vatr functions were dropped by the mother compiler.
- Category: Build & Troubleshooting
- Instructions:
  - Diagnostic: `VATR_TARGET=c VATR_IN=selfhost.vatr VATR_OUT=compiler2.c
    ./vatc_<x>` then `gcc -c compiler2.c` — count `grep -cE '^\}$' compiler2.c`
    (each top-level } = one emitted function). Target 130.
  - A function that PARSES but is NOT EMITTED means an inner statement set
    p->failed=1 (recovered by p_synchronize); the enclosing parse_cfunc still
    returns the FuncDecl only if the body's closing '}' was reached.
  - BUGS FIXED (emitted funcs 7 -> 64): indexed member assign v->data[i]=t
    (SIGSEGV root cause -> IndexStore); && / || binary ops; string literals;
    'else if' chains (parse_block expected '{'); enum == comparison (compare
    .tag); *e = EnumConstruct (cemit double-star); multi-star pointer types in
    struct fields / enum payloads / fn params (consume all '*'s); bare
    'return;'; payload-less enums lower to C enums (TokenKind, BinOp);
    true/false -> 1/0.
  - NEXT BLOCKER: double-pointer typed local declaration `Expr** args = ...`
    (parse_primary line ~1063). parse_stmt's typed-decl lookahead only handles
    single '*' (k1==STAR,k2==IDENT); double '*' needs k4 lookahead. Two fix
    attempts caused SIGSEGV — needs careful re-implementation. Blocks
    parse_primary and ~66 parser/codegen/driver functions.
