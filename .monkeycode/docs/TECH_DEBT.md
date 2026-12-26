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
| 17 | unsigned `/` and `%`: x86 emitted signed `cqo; idiv` regardless of operand type (a `u64`/`u32` dividend with the high bit set gave a signed quotient/remainder); the **self-host VM codegen** also emitted IDIV/IMOD for unsigned operands (only the C backend was correct -- the old "C/VM do unsigned" note was wrong for the VM). | correctness (silent) | S | — | **FIXED Batch 133** — x86: all three div/mod sites (accumulator `emit_x86_binop`, IR `ir_emit_binop`, IR stack-slot) emit `xor edx,edx; div rcx` when the lhs is unsigned (`u_lhs`/`us` = `x_ty_is_unsigned`, mirroring the `>>`→shr/sar split); self-host VM: `std/codegen/codegen.vatr` now picks UDIV(0x0E)/UMOD(0x10) for unsigned lhs (mirroring USHR). VM runtime (`src/vm`) already had the opcodes. Verified C==x86==VM==unsigned reference (`test_u64_div`) |
| 18 | LLVM 21 adaptation (LLVM 14 → 21 C-API). **VERIFIED Batch 132.** Removed const-fold fns (`LLVMConstMul/NUWMul/NSWMul`), bare `LLVMBuildLoad`, global-context ctors are NOT used (already `LLVMConstNull`/`LLVMBuildLoad2`/`*InContext`/`LLVMContextCreate`); no debug-info/ORC-JIT. Deprecated typed-ptr/array APIs (`LLVMPointerType`×20, `LLVMArrayType`×10) → version macros `VATR_PTRTYPE`/`VATR_ARRTYPE` (`LLVMPointerTypeInContext`/`LLVMArrayType2` on ≥17, typed on 14–16). **The real LLVM-21 blocker found & fixed:** under opaque pointers `LLVMGetElementType(LLVMTypeOf(fn))` no longer yields the FunctionType → `LLVMBuildCall2` SIGSEGV on any call; replaced all 13 sites with `LLVMGlobalGetValueType(fn)` (present on 14–21). | usability (portability) | S | — | **FIXED & VERIFIED Batch 132** — installed LLVM **21.1.8**; `cmake -DLLVM_CONFIG=llvm-config-21`; build warning-free; full **CTest 81/81** on the LLVM-21-built compiler (incl. BOOT/NAT/OPT3); `-emit-llvm` yields opaque-pointer IR (`ptr`), AOT runs correctly. LLVM 14.0.6 path unchanged (still builds, bootstraps INTACT) |
| 19 | x86 codegen quality on RSA `mod_full` (256-bit restoring binary long division): instruction-level diff vs gcc -O3 (Batch 135). gcc: 270 insns (arith 123, mem 33, mov 58, cmov 0); Vatric -O3: 391 insns (arith 83, mem 95, mov 149, cmov 0). No cmov on either side. The gap is **register spilling** (gcc keeps R[5]/N[5] in r8-r11/rbx/rbp; Vatric reloads from rbp slots: mem 95 vs 33, mov 149 vs 58), i.e. the accumulator codegen / missing GPR RA (see #9), NOT branch misprediction. | performance (codegen) | L | — | **ACCEPT / documented** — `#unroll(5)` on the fixed 5-limb inner loops measured ~0.3% (10026->10000ms, noise), so loop unrolling is not the bottleneck; the real fix is the GPR register allocator (ROADMAP #1 / #9). Algorithmic note: restoring long division is O(bits*limbs); Montgomery/Barrett reduction is a separate (algorithmic) speedup for both compilers, out of scope here. Also: the chained RSA benchmark is division-bound, so its 5.4x does not represent hash mining (~3.8x, see #19 tests) |
| 20 | Codegen quality for array/loop-heavy code (mod_full 5.24x, hash mix 3.8x vs gcc -O3). **How Zig & Odin do it** (researched): both run an **SSA/IR pipeline + a register allocator + SROA**. Zig's self-hosted x86 backend uses a demand-driven `RegisterAllocator` (allocReg/freeReg/lockReg/spill, evicting the furthest-next-use value, callee-saved regs for values live across calls/loops) over AIR; Odin uses a linear-scan allocator over its IR; both get scalar-replacement (array->scalar) and copy-elimination for free from that pipeline. **Vatric lacks all of it**: the accumulator routes every value through rax -> 133 reg-reg movs (redundant `mov r10,rax; mov rbx,rax` copy-chains) in mod_full, and a local `[u64;5]` array stays in memory (85 rbp accesses vs gcc's 1, i.e. no SROA). Measured (Batch 136/137): the existing opt-in `VATR_RA=1` IR emitter is at PARITY (5.44x vs 5.24x) -- it is a local allocator, not loop-aware; hand-SROA + it = 2.83x; `#unroll` alone 0.3%; no safe peephole removes the rax copy-chains (liveness-dependent). | performance (codegen) | L | — | **PLANNED (multi-batch, ROADMAP #1/#9)** — the only path to close it: (1) SSA/3-address IR already exists (`std/backend/ir.vatr`); (2) add linear-scan RA over it with loop-aware live ranges (Zig/Odin style: furthest-use spill, callee-saved residency for loop-carried values); (3) SROA for local fixed-size arrays; (4) make it the default (remove accumulator/op-stack/pin/promotion) while keeping BOOT/NAT/OPT3 INTACT. Not a peephole; needs the dedicated RA effort. Until then accept 3.8x (hash) / 5.2x (RSA-div-bound) |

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

## Feature 适用范围 / 已知失效场景 (Batch 115)

Batch 114 审计（`FEATURE_AUDIT.md`）后的冻结决策。原则：每个 feature 必须有
"能证明生效"的测试；摆设项标注适用范围，无适用价值的计划直接 DROP。**本批
无代码删除**——5 项"摆设"均非死代码（各有正确性/生效测试；RA 被 selfhost 引用
且为 opt-in）。

| Feature | 状态 | 适用范围 | 已知失效 / 无效场景 | 生效证明 |
|---|---|---|---|---|
| CTFE (`pure`) | 保留 | 含 pure fn 的程序，opt>=3 | 无 pure fn 的程序不触发（多数 benchmark） | `test_ctfe.sh`：fold 成常量、main 内无调用 |
| -O4 迭代 | 保留（安全网） | 有交叉 pass 机会的大程序 | opt3 已不动点时 `-O4==-O3`（当前全部负载） | `test_o4.sh`：-O3==-O4 幂等、收敛 |
| VATR_RA=1 / folding / coalescing | 保留（opt-in，默认关） | 静态可展开索引的标量循环 | 运行期动态索引（randomx `R[d]`）无法分配寄存器→持平；动态索引无 folding 机会 | `test_ir_ra.sh` / `test_ir_ra_arrays.sh`：off==on==C |
| 跳转表 (#14) | **DROP** | — | dispatch 仅占 ~9ms（Batch113：55 vs 64ms）；randomx 瓶颈是栈式 codegen 非分发链 | 不实现（无收益） |
| 热循环不变量驻留 (VATR_HOT) | **DROP (Batch 120)** | — | 不变量喂给可折叠比较/算术时 `cmp/add rax,[mem]` 已折叠为 1 条；提到寄存器反而禁用 mem-fold → sum 35→48ms、mul 48→59ms（回归）；仅喂 imul 的不变量中性 48/48 | 已实现原型并实测后**回退**，不采用（见 FEATURE_AUDIT Batch 120） |
| 指令调度 (Reassociate / List sched, VATR_SCHED) | **DROP (Batch 121-123)** | — | accumulator 全程经 `rax` 串行求值（`add rax,[a]; add rax,[b];…` 每条依赖上一条 rax）+ 栈溢出；AST 重排/指令重排造不出 ILP。实测 left vs balanced：SHA-like 63→64ms、additive 98→99ms（均 0%，噪声内）| 未实现 121 指令列表/122 Reassociate/123 List sched（止损）；见 FEATURE_AUDIT |
| 多寄存器表达式求值 (VATR_MULTIACC) | **PLANNED (Batch 124-126, 未实现)** | — | 真正根因：所有 temp 经 `rax`+栈溢出，单寄存器复用打断重命名→无 ILP。方案：call-free 函数用 rsi/rdi/r8/r9 作寄存器累加栈、Binary 先求 need 大侧到不同寄存器、满则 spill、含 call 回退。代价：`emit_x86_expr` 1200 行/340 处 rax 硬编码需参数化 + 跨 call/div/shift 特判 + VATR_MULTIACC=1 新自举定点 = 专用大批次 | 未在本会话实施（避免半途重写破坏 BOOT/NAT/OPT3）；分析+方案见 FEATURE_AUDIT Batch 124。**Batch 126 指令级证据**：SHA round 每轮 Vatric 229 条 vs gcc -O3 38 条，mov 占 75%(174) vs 26%(10)（reg-reg 中转 156），算术仅 47 vs 24 → 6× 差距主体是 rax 中转 mov；load/store 仅 18（非容量瓶颈）→ 唯一针对性修复=目标寄存器直写（本行方案）|
| 多累加器 (VATR_MULTIACC=1, Batch 127-128) | **保留（门控 opt-in）** | 深 call-free 循环（深度≥6）| 需关闭 loop promotion 腾出池→ shallow/promotion-heavy 负载回归；实测 rsa +16%（大数，与 SHA 同深度类不可分离）| SHA −18%、randomx −6%，sum/aes/blake2b/scrypt/mixed 无回归；默认 MA=0 字节不变。SHA 未达 25%（-18%）。rsa 为已知回归（仅 MA=1）|
| operand-stack 扩容 (edepth 2-5→rsi/rdi/r8/r9) | **DROP for SHA (Batch 125)** | — | edepth 映射确为局部改动（仅 `emit_op_save`/`_restore_rax`/`_restore_rcx` 3 函数）——但**实测 SHA 无操作数栈机器溢出**：round 热循环（sha.s 917–1079）push/pop=0，文件内 6 个 `push rax` 全是 `pop rdi; call` 传参，`pop rax`=0 → 扩 edepth（只影响 edepth≥2=机器 spill）对 SHA 移除量=0 → SHA 0%。randomx 有 17 个真实 `pop rax` 溢出，但其热循环被 loop promotion 占满 6 个池寄存器（r10,r11,r8,r9,rsi,rdi）→ 无空闲。且 rsi/rdi/r8/r9 被 SSE/SHA-NI 内建用作指针，非无 guard 可安全复用 | 未实施（SHA 0% 且通用化需内建/寄存器 guard）；真解见 Batch 126 多累加器（破 rax）|

RA 删除与否存在分歧：见 Batch 115 报告。当前建议**保留**（正确性已测、opt-in、
folding 在 sha256d 上 496→357 mov 有效），删除由用户拍板。

## Feature 准入规则 (Batch 115)

防止"下一个摆设"的制度化门槛：

1. **新 feature 合并前必须同时附带**：(a) 正确性测试（三后端校验和一致 / KAT）；
   (b) **生效证明**——能证明"启用后确实做了事"的测试。例如 CTFE 断言 fold 成
   常量且无调用、-O4 断言 `-O3==-O4` 幂等、RA 断言 `off==on==C`（若声称提速则
   再断言指令/mov 数下降）。**仅"结果正确"不足以证明 feature 生效。**
2. **无生效证明的 feature 不得合并**；默认关的 opt-in 试验性 feature 例外，但须
   在此登记"试验性 / 无性能收益"。
3. **已有 feature 每个大版本 review 一次**（重跑 `FEATURE_AUDIT` 矩阵）；在声称
   负载上无收益的摆设降级为 opt-in 或 DROP，并在上表登记。
4. **删除纪律**：删除前先 `grep` 确认无依赖、移除其测试、跑全门禁（三自举 +
   CTest）。
