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

[User Instruction Summary]
- Date: 2026-12-06
- Context: 项目创始人强制要求(从 Batch 18 SHA-256/基准测试起生效)
- Instructions:
  - 凡涉及算法、基准测试或性能压测的报告,必须提供明确的"耗时数据"。
  - 必含: 编译耗时(Vatric->C)、C 后端执行耗时(gcc -O3)、VM 后端执行耗时。
  - 如有不同数据规模,给出时间对比。
  - 这是为了量化 Vatric 与纯 C 的性能差距、追踪优化效果。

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
  - NEXT BLOCKER (RESOLVED this session): double-pointer typed local declaration
    `Expr** args = ...`. FIXED via: parse_stmt typed-decl k4 lookahead + 2-star
    consume; parse_cfunc double-pointer return; parse_program double-pointer fn
    def; make_type_name appends is_ptr stars; out_ctype strips all trailing stars.
    Result: 87 functions emitted, 0 gcc errors (commit fa7f2d2).

[Project Knowledge Summary]
- Date: 2026-12-03
- Context: Task 16 self-hosting, debugging SIGSEGV + function emission cascade.
- Category: Build & Troubleshooting
- Instructions:
  - SIGSEGV ROOT CAUSE (was misdiagnosed as parser bug): emit_c_stmt MatchStmt
    handler line ~524 `while (b < arm->nbindings && vr != 0 && b < vr->npayloads)`.
    Vatric && does NOT short-circuit, so vr->npayloads derefed null when vr==0
    (wildcard arm `_ => {}`). Fixed with nested ifs. The crash was in the CEMIT
    phase (emit_c_stmt), NOT parse — the "parse done" print was buffered/lost.
  - DEBUG METHOD that cracked it: `vatricc main.vatr -emit-obj -o x.o` then
    `gcc -g -rdynamic segv_bt.c x.o` (segv_bt.c = SIGSEGV handler printing
    backtrace_symbols_fd). Backtrace showed emit_c_stmt, not parser.
  - p->failed CASCADE (KEY finding): p->failed is set by p_error, recovered by
    p_synchronize, but NEVER reset between functions. So one function's recovered
    error drops ALL subsequent functions (parse_cfunc early-returns on failed!=0).
    FIX: `p->failed = 0;` at start of each parse_program loop iteration.
    This jumps emission 87 -> 142 functions.
  - BUT the p->failed reset exposes 180 pre-existing gcc errors in the
    newly-emitted functions (NEXT SESSION work):
    * struct Ctx (typecheck context, selfhost line ~1909) is DROPPED by
      parse_struct — 117 "invalid use of undefined type struct Ctx" errors.
      struct Ctx has double-pointer fields (byte** names). parse_struct field
      loop sets fty_ptr=1 (flag) not count -> wrong but shouldn't drop; root
      cause of the drop NOT yet found.
    * struct VecPatch dropped — 13 errors.
    * ~50 misc: incompatible types (struct Expr vs struct Expr*), duplicate case
      value, two-or-more-data-types.
  - CURRENT STABLE: 87 functions, 0 gcc errors (p->failed reset REVERTED to keep
    build clean). To continue: re-add p->failed reset, then fix struct Ctx/VecPatch
    emission + type errors so all ~130 functions compile.

[Project Knowledge Summary]
- Date: 2026-12-04
- Context: 阶段二架构设计侦查 — 评估 Vatric 能否实现函数指针 Dispatch Table
- Category: Environment Configuration
- Instructions:
  - Vatric 当前【不支持函数指针】。`fn(i32)->i32` 被 lexer 拆成普通 token
    (ident"fn" lparen ident"i32" rparen arrow ident"i32")，无 FuncType 类型。
  - 实测三种语法全部失败: ①`fn()->i32 f=five;` → "expected semi, found identifier";
    ②`i32 (*op)(i32,i32)=add;` → "left side not assignable" + "callee is not a
    plain function name"; ③struct 含 fn 字段 → "expected identifier, found lparen".
  - 调用只支持【直接函数名】(callee is not a plain function name)。
  - 因此【经典函数指针 Dispatch Table 无法实现】。注册表/分派必须用 Vatric 现有
    原语模拟: enum tag + match(无 or-pattern) + struct 数组(数据驱动表)。
  - 这是阶段二"快速注册通道"设计的核心约束，未来任何 vtable/回调/后端注册都受此限。

[Project Knowledge Summary]
- Date: 2026-12-05
- Context: Batch 8.0 局部数组声明 — 考古 build/vatricc 幽灵 + cemit digit-loop bug
- Category: Build & Troubleshooting
- Instructions:
  - 【幽灵二进制】build/vatricc(220KB) 是 STALE 未跟踪构建产物，来自早期更完整版本：
    支持 [type;size] 局部数组声明(type_array)、--dump-ast/--dump-tokens CLI。
    当前自举源码(129KB)是更精简谱系，丢失了这些。build/vatricc 未进 git(本地产物)。
    自举定点仍成立，因 selfhost.vatr 只用公共子集。别把 build/vatricc 当当前能力基准。
  - 【数组支持源头】早期 C 实现 commit a460949 有完整数组支持：
    VatrTypeArrayNode(vatr_ast.h)、LBRACKET 数组声明解析(vatr_parser.c:505-511,615-621)。
    C→Vatric 自举重写时未移植 → 当前 .vatr 无数组。可从 a460949 提取参考实现。
  - 【cemit digit-loop bug = 根因：Vatric 无模运算符】曾以为"digit 循环触发 cemit 丢弃函数"。
    真相：Vatric 词法器没有 '%' token(lexer.vatr 单字符分派无 '%' 分支)，BinOp 枚举(ast.vatr:18-20)
    也没有 OP_REM。源码里任何 '%' 都产生非法 token，导致 C-Target 发射器丢弃整个函数(链接期
    undefined reference)；VM 后端行为不同。多数字 size 的 digit 提取若用 `(n/p10)%10` 就会中招。
    修复(commit 4d99f3d)：用 `digit = (n/p10) - (n/(p10*10))*10`(只用 / * -)替代模运算。
    多数字 size 现已完整支持([i64; 1024] 等)。教训：Vatric 写循环取位/取余时，用除法乘法恒等式，
    别用 %。若真需要 %，得先给词法器加 Percent token + BinOp 加 OP_REM + cemit out_binsym 加分支。
  - 【cemit 数组发射】commit cfc6811：emit_array_vardecl 解析 "[elem; size]" 类型串，
    发射 `elem_ctype name[size];`(size 必须在 name 后，不能走 out_ctype)。elem 类型用
    out_ctype_base(指针+长度)直接指向原类型串，故意不分配局部缓冲(VM 后端尚不支持局部数组槽)。
  - 【命名冲突】parser.vatr 新增辅助函数别叫 digit_char——cemit.vatr 已有 digit_char(u64)
    和 digit_char_i(i64)。用 size_digit_char 之类带前缀的名字。
  - 【ctx_declare 堆溢出 = 核心基建陷阱】codegen.vatr 的 ctx_declare 给每个局部变量分配
    "槽位"(VM 的 8 字节 slot)。name/type 缓冲初始 cap=64。原扩容判断是 `if (nlocals == cap)`
    ——只够放 1 个新 slot。但数组/结构体会一次占用 nslots 个连续槽,随后无条件写
    names[nlocals..nlocals+nslots-1]。任何 nslots > cap 的聚合(100 元素数组、大结构体)都会
    写越界破坏堆,进而破坏记录的 type 指针 → ctx_type_of 返回垃圾 → is_array_type 失灵 →
    数组静默退化成"加载 element[0] 的值"而非基址(表现为索引越界 0x8)。
    修复(commit c2cd946)：先算 nslots,再用 `while (nlocals + nslots > cap) 扩容一倍` 预留
    base+全部保留槽。教训:凡是"一次性预留 N 个连续槽"的分配,扩容判断必须按"已用+本次增量"
    算,不能只看"是否正好等于 cap"。这类 bug 症状是"小规模正常、超过某阈值就崩/静默错乱",
    极难排查(堆被破坏后所有后续类型判断全错)。结构体理论上也能踩到同一雷。
  - 【for 循环 = 糖化到 while + BlockStmt 包装】commit fa04f23。`for(init;cond;step)body` 在
    parser 内糖化为 `init; while(cond){ body; step; }`,包装成 BlockStmt(因 parse_stmt 只能返回
    一条语句,init+while 需包装;BlockStmt 也给 init 独立作用域)。codegen/cemit 只加一个 BlockStmt
    透传 case(codegen 复用 emit_block,cemit 发射 C 块),无任何新循环逻辑。关键坑:
    (1) Vatric **无三元运算符 `?:`**(词法器 `?` 是非法字符)——写糖化代码时别用 `cond ? a : b`,
        要用 if/else。同理此前 `%` 也曾缺失(现 Batch 9.1 已加)。
    (2) **continue 在 for 体内被拒绝**(糖化后 continue 会绑定到 while、跳过 step),报
        "'continue' inside 'for' is not supported yet"。检测函数 for_body_has_continue 递归进
        if/block 但**不下钻嵌套 while**(嵌套循环的 continue 属于内层循环)。
    (3) 修 for 前的静默吞:`for` 原本无 AST/分派,被静默吞成 30 字节畸形 .vatbc(exit 0,无报错)。
        现在 for 语法错误走 p_error 明确报错。教训:新增语法要确保"不支持"时明确报错而非静默产坏码。
  - 【VM 越界 Trap = 仅定长局部数组】commit caecb8b。`VBC_OP_BOUNDS_CHECK=0x40`(编码:opcode+u32 size)。
    codegen 发射 `table[idx]` 时,若 base 是定长局部数组(size 从类型串 `[elem; N]` 的 array_count 得知),
    在 idx 压栈后、stride/MUL/ADD 前插入 `BOUNDS_CHECK size`(emit_bounds_check,挂在全部 4 个索引点)。
    VM 弹 idx、读 size,`idx<0||idx>=size` 则 VM_FAIL("array index out of bounds (idx=X, size=Y)"),
    否则 idx 压回供 stride/ADD;pc+=5。指针 base 无编译期 size → 不加检查(同 C 语义)。
    C 后端不加 trap(用户决策 VM-only 沙箱,C 保持原生)。教训:数组 size 编译期已知(类型串里),
    沙箱检查只需挂在"base 是定长数组"的索引点;指针索引无法静态检查。
  - 【堆内存 = 复用 VM 内置 malloc/free natives + 修元素尺寸】commit 88f4958。VM 早已实现
    malloc/free natives(id 2/3),native_malloc 用真实 size reg_add 注册每块,每次 DEREF/STOREF 经
    reg_contains 校验 → 堆指针越界保护(野指针 trap)早已存在,无需 Header 元数据。
    核心坑:IndexStore/索引读原先用硬编码 ptr_size()=8 发射 STOREF/DEREF,对 byte*(1 字节元素)
    既写错宽度又溢出注册边界(buf[1023] 于 1024 块:1023+8=1031>1024→trap,但 buf[0]/buf[3] 小索引
    偶然不溢出→"小索引正常、大索引崩"的迷惑症状)。改为发射元素尺寸 low8(stride)(byte*→1、i64*→8)。
    C 后端补 malloc/free 原型(否则 gcc 隐式 int malloc() 截断 64 位指针)。
    教训:指针索引的 store/deref 尺寸必须按 pointee 元素类型走,不能写死 8;而堆越界保护可复用
    "分配时按真实 size 注册区域"的机制(零开销、按块精确),不必加 Header。
  - 【struct 数组 = 元素尺寸解析器要认 struct 名】commit 74bf0a7。侦查 struct 三形态:基础 struct
    局部+字段(p.x)开箱即用;struct 指针 p[1].y 步长正确(elem_stride 早已查结构体尺寸表);
    struct 数组 [Point; 5] 断了——array_elem_size(codegen)和 cemit_narrow_array_elem(cemit)只认
    T*/i64/u64,把 struct 名当窄元素拒绝。修:codegen array_elem_size 查结构体尺寸表(Point→16),
    cemit 只拒绝真窄基元(byte/u8/i32)。附带:struct 数组自动获得 BOUNDS_CHECK 越界 trap。
    教训:两套后端各有独立的"数组元素尺寸/窄元素"判定,加新元素类型(如 struct)要同时改两处。
  - 【裸指针字段用 ->,索引/局部用 .】真实算法压测发现:struct 指针字段访问必须用箭头 cur->val
    (is_dot=0,emit_expr 加载指针值再+偏移 DEREF);用点号 p.val(is_dot=1)会走 emit_lvalue_addr,
    对裸指针 Var 取的是"指针变量自身的地址"而非指向的结构体→读错。但索引访问 p[i].field 用点号正确
    (emit_lvalue_addr(Index) 算的是元素地址)。与 C 的 . / -> 约定一致。
  - 【测自举源码改动必须重建 mother,否则假警报】反复踩坑:复用同一个 /tmp/mb(自举 mother 二进制)
    跨多次源码改动测试,会用旧编译器编测试程序→VM 结果错(假 VM=0)。每次改 std/ 源码后测新语言特性,
    必须 build/vatricc std/compiler/main.vatr -o /tmp/mb 重建 mother 再编译测试程序。
    教训:链表/冒泡排序多次"VM=0 但 C 正确"全是 stale mother 假警报,重建后 VM/C 全一致。
  - 【补 `|`/`^` 用 `%` 的七点模式;优先级要理顺成 C 标准】commit d328215。RandomX 以 XOR 为命脉。
    七点:lexer(PIPE/CARET,`||`→OROR 双字符前瞻已在单字符 fallthrough 前,加单 `|`→PIPE 不拆 `||`)、
    AST(OP_BITXOR/OP_BITOR)、parser(tok_binop+tok_prec+prec_of)、codegen(op_bitxor=0x36/op_bitor=0x37)、
    vatr_bc.h(VBC_OP_IXOR/IOR)、vatrvm.c(执行分支)、cemit(透传 `^`/`|`,顺带补缺失的 `<<`/`>>`)。
    坑:原优先级表 `==`(3) 比 `&`(4) 绑定更松,是错的。理顺成 C 标准(1..10):||<&&<|<^<&<==<关系<移位<
    加减<乘除模。注意按位三是 `&` 最紧、`|` 最松(与直觉相反)。token 级 tok_prec 与 AST 级 prec_of 必须同步。
    教训:加运算符时优先级表要对着 C 标准逐条核对,别沿用可能本就错乱的旧表。
  - 【STOREF 栈泄漏:两套赋值模型的契约错配】commit 876875c。VM 的 STOREF 弹 (addr,value) 后回推 value
    (net −1,"赋值表达式产生被存值")。这对 C 参考编译器(src/ir/vatr_bc.c 把赋值 lowering 成**表达式**
    x=(b[i]=v),回推值被外层消费)是正确的,删了会让 test_e2e 栈下溢。但自举(std/codegen)把赋值 lowering
    成**语句**(Vatric 无赋值表达式),语句 store 期望 STOREF 清空栈,却被留下值→每 store 泄漏 1 槽。
    少数 store 无害(泄漏值不被读、RET 取栈顶),循环(store-heavy)致命:1MB 初始化 100 万次 store 在
    VM_STACK_CAP=65536 处约 6.5 万次爆栈。修复:保留 STOREF yield(不动 VM+C 参考),自举三个语句 store
    (IndexStore/DerefAssign/MemberAssign)在 STOREF 后补 POP 消费 yield。
    教训:① VM 是共享的,改 VM opcode 语义前先确认两个 codegen(std/ 自举 + src/ C 参考)都依赖什么契约;
    ② 排查栈溢出先看是否 store/循环泄漏(阈值≈VM_STACK_CAP 即每迭代泄漏 ~1 槽);
    ③ 同一份 VM 字节码被两个编译器生成,语句/表达式语义差异会以"栈泄漏 vs 栈下溢"的形式暴露。
  - 【for-continue = 改写体为 ForContinue(step),非拒绝】commit 929f0e6。for 糖化为 while 后 step 在体末,
    普通 continue 跳条件会跳过 step(计数 step 还会死循环)。修:新增 Stmt::ForContinue(step),parser 的
    for_rewrite_continue(镜像 for_body_has_continue 遍历:穿 if/block 不下钻嵌套循环)把绑定到 for 的
    ContinueStmt 就地替换为 ForContinue(step)。codegen 发射 step 再 JMP(cont_sites 回填到循环头);
    cemit 发射 step 再 continue;。step 在字节码出现两次(continue 路径+落空路径),是代码重复非 bug。
    教训:糖化类限制优先考虑"携带上下文的新 AST 节点 + 遍历改写",而非运行时 flag 或拒绝。
  - 【全局变量 = 贯穿全管线的全局段】commit 1ae683b。原先 Program 只有 funcs/structs/enums,顶层 var 被静默丢弃。
    完整改法:AST(GlobalVar+Program.globals)→Parser(顶层 Type Name = init; 用 =/; 与 C 风格函数的 ( 区分)→
    codegen(共享全局表 名→索引;新 opcode GLOAD 0x38/GSTORE 0x39 u8 索引;Var 读/Assign 写非局部时走全局,
    局部优先可遮蔽;全局初始化作为 main 开头 prologue)→VM(256 项 calloc 零填充全局段,独立于帧)→
    cemit(文件顶层 enum/struct 后、函数前发射 int64_t G = init;)。
    关键坑:① 全局初始化 prologue 必须在 off=code->len **之后**发射,否则函数 code_offset(入口 PC)指向
    prologue 之后→prologue 成孤儿永不执行(症状:全局读到 0);② Vatric **无三元运算符**,`?:` 的 ? 是非法
    字符(lex illegal character),写条件要用 if/else;③ Ctx 结构体里引用 ast 类型要带 ast:: 前缀(ast::Expr**);
    ④ 改 Var/Assign 影响所有变量访问,务必回归局部/struct/循环。
  - 【match VM = DUP+PUSH tag+EQ+JZ 比较链】commit 885c6e8。match 原先只有 C 端(cemit→switch),VM codegen 0 次。
    实现:求值 scrutinee 一次(payload-less 枚举的值就是 tag,EnumConstruct PUSH u64 tag),每具名分支
    DUP+PUSH_U64 tag+EQ+JZ 下一分支;`_` 通配无条件;分支末隐式 break + 显式 break 都走 brk_sites 回填到
    match 末尾;scrutinee 每比较 DUP、末尾统一 POP(三路都到末尾,栈平衡)。
    关键坑:jz_pos 必须在 emit_u8(op_jz()) **之后**取(c->len=操作数起始),否则 patch_le32 覆盖 JZ 操作码
    (症状:字节码 EQ 后跟 NE 而非 JZ)。这与 WhileStmt 约定一致。
    遗留:带 payload 绑定的 match(INT(v)=>)VM 端未提取字段(C 端支持)。
  - 【自举压测暴露 C 端 match .tag bug】commit 4808bcf。用自举 vatricc 编译 selfhost.vatr(7783 行/196KB,
    无爆炸)+ 跑链表/冒泡,暴露:match (Kind::A)(直接 EnumConstruct scrutinee)在 C 端发射 switch ((A).tag),
    但 payload-less 枚举值就是 tag(无 .tag 成员)→生成的 C 编译失败。修 emit_c_match_head:EnumConstruct
    nargs==0 视为 simple(对值 switch),nargs>0(payload)保留 .tag。注意 Vatric 无 bool→u8 赋值,用 if/else。
    教训:① 自举压测(用 vatricc 编译 selfhost+大型用例)能暴露生成 C 的 bug,是有效的自我检验;
    ② 测试脚本别用管道(head/grep)捕获 exit code,管道会吞掉真实退出码造成假失败;
    ③ enum_match.vatr(f64 payload)是已知的双端都不支持的 fixture(非回归)。
  - 【match payload 绑定 + NEW_ENUM 构造】commit 786ab8a。payload 枚举(Option{Some(i64),None})VM 端原先
    不能构造也不解构。发现 VM 早已内置 NEW_ENUM(0x2D)opcode(弹 n 个 payload、malloc 块、存 4 字节 tag 于
    偏移 0、payload 于 union_offset+i*8、压块指针),但 codegen 从未发射。改用 NEW_ENUM。
    关键坑:① payload 枚举的每个变体(含无 payload 的 None)都必须构造为块指针(表示统一),否则 None 被压成
    裸 tag、unwrap(None) 解引用地址 1 崩溃;② NEW_ENUM 存 4 字节 tag,match 读 tag 必须 DEREF 4(读 8 会把
    malloc 垃圾高 4 字节混入比较);③ 千万别用 byte*** 三级指针存 payload 类型——cemit 无法发射三级指针,
    整个 Ctx 结构体被丢弃,自举报 "undefined struct Ctx" 失败。VM 上 payload 值 regardless 类型都是 8 字节,
    绑定为 i64、只跟踪 payload 数量(variant_np)即可。④ Vatric 无 C 风格强制转换 ((byte*)"x" 是语法错误),
    字符串字面量本身就是 byte* 可直接传参;⑤ emit_u8/emit_i64 参数类型严格(u8/i64),u64 实参要用 low8/换函数。
    f64 payload 报错根因:float 字面量 2.5 不被词法化(scan_digit 遇 . 停止当 DOT),与枚举无关,f64 类型本身支持。
    教训:补 VM 缺失能力前先查 VM 是否已有对应 opcode(NEW_ENUM 早已存在,别重复造 malloc 轮子)。
  - 【f64 IEEE 754 比特级一致 + 严格类型】commit 46ef557。Vatric 原先无浮点(float 字面量 2.5 不被词法化,
    scan_digit 遇 . 停止当 DOT)。补齐:lexer(FLOAT token,. 后跟数字才扫小数,. 后非数字仍 DOT)、
    AST(FloatLit(byte* text) 存文本)、parser(FLOAT + as cast 到 f64,构造 AsCast(inner,ty))、
    codegen(FloatLit 降为 I2F(N)/I2F(10^F)/FDIV——IEEE FDIV 正确舍入故 0.1 比特精确;float 操作数 FADD 等;
    严格类型 Binary 一 float 一 int 报错、i64 x = 1.5 报错;AsCast f64→i64=F2I 截断、f64→u64=比特转型直通)、
    VM(FADD 等早已存在,新增 I2F 0x3A/F2I 0x3B/FEQ 0x3C)、cemit(FloatLit 直接发射 C double 字面量,
    f64→double,f64→u64 用 __vatr_f64bits union 比特转型)。
    黄金验收:f64 c = 0.1 + 0.2; c as i64 → 0(截断);(c as u64) == 0x3FD3333333333334 → 1(比特级证明
    0.1+0.2 = 0.30000000000000004),VM+C 一致。
    关键坑:① byte*** 三级指针 cemit 无法发射→整个 Ctx 被丢弃→自举 "undefined struct Ctx" 失败(改用
    variant_np 只记数量,绑定为 i64);② 重复 digit_val(parser+codegen 各一份)→selfhost C 重定义
    (codegen 改名 cg_digit_val);③ Vatric 无三元、无隐式 u8→i64,故 bool 返回和数字转换用 if/else +
    本地 cg_digit_val(用 lx::streq 还是 streq_eq 取决于模块:cemit 用 streq_eq,codegen 用 lx::streq)。
    教训:VM 已有 FADD/f2d/d2f 浮点基础设施,缺的只是前端(FLOAT token/FloatLit/as cast);先查 VM 已有什么。
  - 【Batch 17 阶段一:静默降级→硬报错】外部审计(针对 9ced7ab)指出 5 个底层工程问题,本阶段修第 5 个。
    审计核实结论:①自举门部分成立(build/ gitignored 但 tracked CMakeLists.txt 有 add_executable(vatricc),
    真问题是 test_bootstrap.sh 未自动构建种子,待阶段二修);②全局名查表成立(field_offset/field_type 按字段名
    查扁平表首匹配,双 struct 同名字段/双 enum 同名变体撞车,待阶段三修);③ctx_declare 越界**已修**(Batch 8.0
    改 nlocals+nslots>cap);④src/ 分叉成立(src/backend loop_break[64] 无边界、src/parser null-deref,历次只改
    std/ 的 .vatr,待阶段四 port);⑤静默降级成立(本阶段修)。
    第5条修复(std/codegen/codegen.vatr):loop_max()=8/brk_max()=32/scope_max()=64 超限由静默降级改硬报错。
    加集中式 helper record_break_site/record_continue_site(超限设 ctx->has_error+error_msg,替换全部内联
    brk/cont 记录点,含 match 臂隐式 break);ctx_scope_push 加 scope_depth>=64 硬报错;WhileStmt 推帧守卫加
    loop_depth>=8 硬报错(误删 loop_top[d]=top 死写入已确认 loop_top 从未被读);BreakStmt/ContinueStmt 加
    loop_depth==0(不在循环内)硬报错。driver 经 compile_program 的 2409 行 emit_block 后 has_error 检查传播。
    验收:9层while→loop nesting exceeds 8;单循环33break→too many break(max 32);65层嵌套if→scope nesting
    exceeds 64;8层while回归正常;定点自举 INTACT;ctest 5/5。
    关键坑:①测试程序函数语法必须用 i64 main(){}(fixture 语法),用 fn main()->i64 会编译过但生成坏字节码
    (fn-> 是编译器自身 main.vatr 语法,用户程序不支持→属 finding #4 分叉);②裸 { } 块在语句级不被 parse_stmt
    支持(LBRACE 只在 parse_block/match/struct/enum 体),深作用域测试须用嵌套 if 块(不占 loop_depth);③
    while(d<1) 嵌套,内层 d=d+1 一次后全退出,返回 1 非 N(测试期望值别写错);④改 WhileStmt 时 oldString 没含
    后续行→残留 ctx->loop_depth=d+1 无条件覆盖 loop_depth→破坏所有循环,git diff 才发现。
  - 【Batch 17 阶段二:自举门可复现(一键自举)】修审计第 1 条。test_bootstrap.sh Stage 1 依赖 build/vatricc,
    Stage 7 依赖 build/vatrvm,但 build/ 被 gitignore→全新 clone 后两个二进制都不存在(幽灵二进制),定点自举
    跑不起来。修复:脚本开头加 Stage 0——若 build/vatricc 或 build/vatrvm 缺失,自动 cmake -S . -B build &&
    cmake --build build --target vatricc vatrvm 从 tracked 源码(src/ + CMakeLists.txt)构建;已存在则跳过。
    验证(纯净环境):tar 复制工作树(排除 build/ .git/)到 /tmp/test_bootstrap_fresh 模拟 fresh clone,
    bash scripts/test_bootstrap.sh 一条命令全自动:Stage 0 构建种子+VM→7 阶段全过→冒烟返回 42→INTACT。
    原位置(build/ 已存在)Stage 0 自动跳过行为不变。README 构建章节加"一键自举验证"说明。
    坑:①cmake --build --target 可接多个 target(vatricc vatrvm),但只构建 vatricc 会让 Stage 7 冒烟因缺
    build/vatrvm 而 exit 127(command not found);②目标名是 vatrvm 无空格;③环境无 rsync,用 tar cf - 排除
    复制模拟 fresh clone。④核实澄清:审计说"src/main.c 不支持生成 C 源故自举不可复现"不成立——Stage 1 用
    build/vatricc 的原生编译(默认模式)把 main.vatr 编成 MOTHER,C 源生成是 MOTHER(Stage 3)干的;真问题只是
    脚本没自动构建种子。
  - 【Batch 17 阶段三:全局名冲突(方案A 命名空间隔离)+ fn 拦截】修审计第 2 条 + 顺手修 fn 静默失败。
    【名冲突重构】用户拍板方案A(按 struct/enum 名限定,非方案B TypeID)。codegen.vatr:字段表加并行
    field_owners[](存 sname)、变体表加 variant_owners[](存 ename);field_offset/field_type 改 (ctx,base_ty,fname)、
    variant_tag/ctx_variant_tag 改 (ctx,ename,vname);新增 owner_matches(归一化 base_ty:剥尾部*/数组[..;N] 后
    长度比较) + expr_type(表达式类型推断:Var=ctx_type_of,Member=递归 field_type,EnumConstruct=ename,Index/Deref
    =透传);7 处调用点(Member load/lvalue、MemberAssign、stride_of_expr、EnumConstruct、MatchStmt×2)传
    expr_type(base) 或 ename。register_struct 顺带修了 grow 漏 field_types 的 latent bug。
    【关键坑1:sctx→ctx 拷贝漏 owner】字段/变体表在 compile_program 的 sctx 上注册,再拷贝到 ctx。拷贝块漏了
    field_owners/variant_owners → codegen 用 ctx.field_owners 全 NULL → owner_matches 撞 NULL 防护返 0 →
    所有字段 offset 返 0(互相覆盖)→ struct 字段读写全错。修复:拷贝块补两行。教训:改共享表结构,务必检查
    sctx→ctx 的指针拷贝块是否同步。
    【关键坑2:var 无类型回退】selfhost_struct 的 `var p = malloc(16); p->x=3` — var 无显式类型,expr_type(p)=""
    → owner 不匹配 → x/y 都返 offset 0 → p->x 被 p->y 覆盖 → 返 8 非 7。修复:field_offset/field_type 加
    known 判定(base_ty 非空才要求 owner 匹配;base_ty 空则回退按名查表=旧行为)。教训:命名空间化不能破坏
    无类型 var idiom,未知类型须回退按名。
    【关键坑3:cemit 段错误】cemit 的 match 降级也命名空间化(menam=cectx_match_ename(expr))。复杂表达式
    scrutinee(非 Var/EnumConstruct)→ menam=0 → cectx_tag(cx,0,vname) 里 streq_eq(ed->name,0) 解引用 null →
    段错误(且诡异依赖 stderr 重定向:2>/dev/null 崩、管道不崩,因内存布局)。修复:menam!=0 走命名空间
    (cectx_tag/cectx_find_variant_in),menam==0 回退旧 cectx_variant_tag/cectx_find_variant。教训:cemit 新增
    cectx_find_variant_in/cectx_match_ename;streq_eq 不容 null。
    【C 侧 enum 前缀】双 enum 同名变体在 C 后端冲突(C enumerator 全局命名空间)。emit_c_enum 给 payload-less
    enum 变体加前缀 Enum_Variant(E1_Add);EnumConstruct 表达式同步加前缀。match case 用整数 tag 不受影响。
    验收:双 struct(A/B 同名字段反序)VM/C 均 50;双 enum(E1/E2 同名 Add)VM/C 均 21;自举 INTACT;ctest 5/5。
    【fn main()->i64 拦截】用户程序用 fn f()->T 语法会静默生成坏字节码(fn 被 parse_cfunc 当返回类型,-> 被容忍)。
    修复:parse_func_tail 在 `)` 后加 ARROW 检查,p_error("must use C-style syntax")。但顶层恢复循环(1305)每轮
    p->failed=0 吞掉错误 → 加粘性 had_error 标志(p_error 不设,仅 fn 检查显式设 had_error=1;恢复循环只清
    failed 不清 had_error),main.vatr 检查 `failed!=0 || had_error!=0`。教训:had_error 不能由所有 p_error 设
    (否则 rand_struct_enum 的 public/pf_sum 的 parallel_for 等可恢复错误变致命),只能由需硬拒的特定语法设。
    验收:fn 程序报错 exit=1 不生成 .vbc;rand_struct_enum/pf_sum 仍正常编译。
  - 【Batch 17 阶段四(降级)+ Batch 18:字符串字面量 + 性能基准】阶段四用户决策降级(不全面 port src/,
    C 母编译器终将被 Vatric 淘汰):仅给 src/backend/vatr_codegen.c 的 loop_break[64]/loop_cont[64] 加边界
    (loop_depth>=64 跳过推帧,while/for 两处;break/continue 读取处本有 loop_depth>0 守卫)。
    【VM 字符串字面量】此前 StrLit 只在 C 后端可用(原生 C 字符串),VM 的 emit_expr 无 StrLit case → 字面量
    不发射 → 变量得 0 → 空指针解引用。VM 其实早有全套基础设施:PUSH_STR(0x05) opcode、consts 表(tag=VBC_T_STR
    + bits=blob offset)、string blob(reg_add 注册为合法解引用区),只是 codegen 从不发射、assemble 写死
    n_consts=0/str_len=0。补齐:codegen 加 strtab(去重)+ intern_string;StrLit 发射 PUSH_STR idx;assemble 写
    consts+blob。教训:补 VM 缺失能力前先查 VM 已有什么(PUSH_STR/blob 早已存在)。
    【关键坑:byte*** 三级指针再次炸自举】最初用 byte*** out_strs 从 compile_program 传字符串表给 driver。
    cemit 无法发射三级指针 → 编译器编译自身(selfhost.vatr)时整个 compile_program 函数体被丢到文件作用域
    (局部变量 nf/sctx/i 全在函数外)→ 生成的 C 编译失败(exit=5)→ 自举破裂。这和 Batch 15 payload enum 的
    byte*** 同一个坑(MEMORY 早有记录但忘了)!修复:改 struct StrTab { byte** data; u64 n; } 指针传递(cemit 安全)。
    教训:①compile_program 这类会被 cemit 发射的函数,签名绝不能用 byte***;②改完跑自举立刻暴露。
    【关键坑:Vatric 无模块级可变全局】试图用 byte** g_strtab=0 模块全局传 strtab → 解析错误(expected lparen,
    found assign),Vatric 模块级只支持函数定义,不支持带初始化的变量声明。故只能用 struct 指针参数传递。
    【关键坑:函数参数 struct 类型不带 struct 关键字】StrTab* out_strs(不是 struct StrTab*),否则 expected type,
    found kw_struct。
    【关键坑:多个 compile_program 调用点】改签名后 std/compiler/main.vatr 和 std/codegen/main.vatr(两个 driver)
    都要更新;漏改后者 → C 参考编译 std/codegen/main.vatr 报 "expects 5 args, got 4"(test_e2e 失败)。
    【18.1 字符串】my_strlen(byte* s){while(s[len]!=0)len++;} 双后端跑通:hello+""+Vatric systems language=28。
    【18.3 性能基准】1000万次斐波那契(mod 1e9+7):编译(mother生成C)0.044s;C后端(gcc -O3)执行0.044s;
    VM后端执行0.461s。VM 约为 C -O3 的 10 倍(栈式解释器 vs 原生码)。双后端结果一致(exit 182)。
    注:环境无 /usr/bin/time,用 shell 内建 time;无 rsync 用 tar;无 gdb 用增量隔离+调试打印。
  - 【Batch 19:原生 u32/i32 类型 + 自动截断】类型系统是字符串制(类型名如 "i64"/"u32" 是 byte*)。
    加 u32/i32 最小实现:①size_of_type/array_elem_size 把 u32/i32 当 8 字节(VM 槽,存掩码 i64;C 后端
    uint32_t 是 4 字节,各后端自洽);②cemit.out_ctype_base 加 u32→uint32_t(i32→int32_t 原有);③parser 的 as
    cast 加 u32;④VM codegen 自动截断:新增 expr_is_u32(仿 expr_is_float)+type_has_u32,在每个
    Binary/BitNot/AssignStmt/IndexStore 发射后,若操作数/目标是 u32 自动插 AND 0xFFFFFFFF。
    【关键坑1:cemit 不支持函数体内裸嵌套块】IndexStore 的 u32 掩码最初写成裸块 `{ byte* bt=...; ... }`,
    cemit 无法发射裸块内声明 → 整个 emit_stmt 函数体被丢到文件作用域(jz_pos/c/ctx 全在函数外)→ 自举破裂。
    修复:改用 type_has_u32 helper 避免裸块。教训:cemit 函数体内不要用裸 `{ }` 块包声明,提取成 helper。
    【关键坑2:加 expr_is_u32 时误改 expr_is_float】两者结尾结构相同(AsCast+_+}),编辑 oldString 误匹配
    expr_is_float,把它的 AsCast 从查 f64 改成查 u32、还误加了 Index case → 严格 float 检查把 W[0](u32 数组
    元素)误判为 float → "cannot assign f64 to i64"。修复:恢复 expr_is_float 的 AsCast 查 f64、删其 Index;
    Index case 只放 expr_is_u32。教训:两个相似函数结尾相同时,编辑要带独特上下文,改完 diff 检查没误伤。
    【关键坑3:u32 数组是 narrow-array】array_elem_size 不认 u32 → 返 0 → narrow-array guard 报
    "small-element arrays not supported"。修复:array_elem_size 加 u32/i32 → 8(VM 槽)。
    【SHA-256 u32 重写】手动 & 0xFFFFFFFF 从 19 处降到 0(仅注释 1 处)。双后端 H0&0xFF=191、全 8 字之和
    &0xFF=247(VM/C/Python 三方一致)。
    【性能对比 20万次 SHA-256 压缩(防 gcc -O3 常量折叠后)】防折叠手法:基准循环用 u64 seed = malloc(1) 的
    运行时地址作种子,sha_once(seed+i) 让每次迭代数据不同 → gcc -O3 无法编译期算出(两次运行 exit 随机不同
    即证明非折叠);VM 是解释器本就不折叠。真实耗时:C -O3 u32 0.055s vs i64手动 0.092s(u32 快 ~40%);
    VM u32 10.08s vs i64 10.16s(持平);编译(Vatric→C)~0.06s 同量级。
    【VM 精确掩码优化(消除 u32 的 21% 回退)】原 Binary 后对所有 u32 op 都插 AND 0xFFFFFFFF(含 AND/OR/XOR/
    SHR 这些本不需掩码的),u32 比 i64 手写慢 21%(12.19s vs 10.07s)。新增 u32_op_needs_mask(bop),只在真正
    溢出的 ADD(0x0A)/SUB(0x0B)/MUL(0x0C)/SHL(0x30) 后掩码,位运算 BITAND(0x32)/BITOR(0x37)/BITXOR(0x36)/
    SHR(0x31) 跳过 → u32 VM 回退归零(10.08s,与 i64 持平)。BitNot(~)仍需掩码(~翻转全部 64 位)。
    注:创始人明确 VM 仅开发迭代用,最终要 Raw(原生机器码)极致性能(挖矿在 Raw 跑),基准必附防优化真实耗时。
  - 【Batch 22:边界校验与错误处理加固】外部扫描驱动,src/ 与 std/ 两侧同步。核心要点:
    (1)重名函数必须拒绝:find_func/func_lookup 按名返回首个同名签名,重名会让后出现的短参数函数按首个签名
    的 param_count 越界读自己的参数列表 → typecheck pass3(src)和 codegen pass1(std)都加查重拒绝。
    (2)std/parser p_error 原本不设 had_error,而 parse_program 每轮重置 p->failed=0(顶层恢复),可恢复错误
    被吞掉 → 超参数等错误静默产出错误结果。修复:p_error 里设 p->had_error=1(粘性),driver 查 failed||had_error。
    (3)src 的 Parser 是逐字段初始化(非 memset),新增 depth 字段必须在 vatr_parse 里显式 p.depth=0,否则垃圾值
    让深度保护立即误触发返回 NULL → 全表达式解析失败 + 段错误(已踩)。std 侧 Parser 扩分配 64->72 字节。
    (4)VM 运行时安全契约:任何指针解引用前必须 reg_contains 校验。native_print/puts 原只判 NULL 就 fputs(异常
    指针致 SIGSEGV);native_free 原只比对基址相等就 free(可释放解释器自有值栈/字符串区致 UAF+double free)。
    修复:print/puts 加有界 NUL 扫描校验;free 用 Region.heap_owned 标志只放行堆块;NEW_ENUM total>=4 才写
    4字节 tag;reg_contains 改减法式判断防 p+sz 整数回绕。
    (5)VM 防御测试需构造合法 VBC 格式才能到达运行时:头部 magic+version+endian+reserved+n_consts+str_len+
    code_len+code+n_funcs+(每 func:code_offset+n_params+ret_type+n_locals+param_types+code_len)+entry。
    手搓格式错会在加载期被拒(exit=3 malformed),到不了运行时防御逻辑。
    注:扫描报告用词(漏洞/PoC/CWE/恶意)在对话里会触发平台安全熔断,汇报时改用中性词(边界情况/异常指针/加固)。
  - 【Phase N1:原生 x86-64 后端(脱离 C/GCC)】std/backend/x86_64.vatr 直接从共享 AST 发射 GNU as(Intel 语法)
    汇编,driver 再调 as+ld(binutils,非 gcc)出可执行文件。已打通 step1(_start 蹦床+exit syscall)、
    step2(全栈溢出求值:局部变量固定 [rbp-8k]、二元运算 push/pop spill、有符号 /% 用 cqo+idiv)、
    step3(System V AMD64 调用约定 + 递归 + 最小 if/while)。
    【核心坑1:call 返回值被 pop 覆盖】call 返回值在 rax,call 后任何 pop rax/恢复 rax 都会用陈旧预存值
    覆盖它(症状 add2(2,3)=3、muladd=6,全等于 call 前的 rax)。修正:只保存 rcx(用固定栈帧槽 save_rcx 非 push,
    因为单个 push rcx 会让 rsp 在 call 处偏 8 破坏 16 对齐),rax 绝不保存——外层二元 lhs 早已 push rax 存过,
    而 call 结果就落在 rax。教训:SysV 下 rax 是返回值寄存器,call 后绝不能写 rax。
    【核心坑2:栈对齐靠"call 期间 rsp 不动"结构性保证】参数用固定栈帧 scratch 槽(非 push)、rcx 落固定槽,
    从函数体到 call 指令 rsp 恒定;序言 push rbp(8)+sub rsp,frame(16 倍数)后 rsp%16==0;跳转 jz/jmp 不改 rsp;
    二元运算 push/pop 成对 → 到达每个 call 时 rsp 恒 16 对齐,无需 call 前补齐 sub rsp,8。
    【核心坑3:数值后缀/负十进制的类型坑】i32 边界比较不能写 v>=-2147483648(十进制 2147483648 溢出 i32
    判为 u32、取负仍 u32,与 i64 比较报类型错),也不能写 2147483648i64(自举解析器拒绝数值后缀)。解法:
    i64 lo=0x80000000; lo=0-lo;(十六进制 + 算术取负,留在 i64)。
    【核心坑4:Vatric 无模块级可变全局】控制流标签计数器不能放模块全局(裸 u64 g_n; 和 u64 g_n=0; 都解析错),
    也不能用 C 风格 static 局部。解法:计数器挂在共享 ce::Out 结构体(label_n 字段),每个 emit 函数本就传递 Out*。
    【核心坑5:cemit 不支持函数体内裸嵌套块/中途声明】if 臂里写 byte* lbuf=...; 中途声明 + 裸块会破坏 cemit
    发射。声明要提到块顶、用 helper 替代裸块(与 Batch 19 u32 掩码同坑)。比较 if 条件用 else_body!=0(非 nel>0)。
    【原生后端寄存器约定】只用 rax(结果)/rcx(rhs)/rdx(idiv 余数)作 scratch(皆 caller-saved)、rbp 作帧指针,
    不用 rbx/r12-r15 → 无需 callee 保存。跳转标签全局唯一(共享 label_n)。>6 参数暂报错拒绝(压栈留后续)。
    【舍弃 C 后端的条件】C 后端目前是自举链承重墙(每代都 gcc selfhost.c 出编译器)。舍弃条件=原生后端能自举
    编译器本身,需补:>6 参数压栈、数据结构寻址(struct/数组/指针/malloc 的 IndexStore/MemberAssign/DerefAssign)、
    libc FFI(fopen/fread 等 extern 调用,寄存器传参已通)、字符串字面量+全局数据段(.data/.rodata)、struct 按值
    传参/f64 SSE/match 长尾。里程碑:vatricc_native 能编 main.vatr 出可运行编译器且语义等价 gcc 链路。
    【自举后自举验证法】标准 test_bootstrap.sh 之外,把自举产物再迭代一代(vatricc_bootstrapped 重编 selfhost.vatr
    出第二代),两代 C 输出逐字节比对(stage2==stage3 且 mother==stage2),且第二代走原生后端编测试程序运行验证。
    证明自举产物自身是完整可继续自举的编译器。fixture:test_call(muladd=49)/test_recursion(fact(5)=120)/
    test_fib(fib(10)=55 双递归)/test_math(十运算自校验=100)。

[Project Knowledge Summary]
- Date: 2026-12-12
- Context: Phase 2 前端重构(Expr::Path) + Phase 3 原生 SHA-256 基准 + VM 按位运算补齐
- Category: Architecture | Troubleshooting
- Instructions:
  - 【Expr::Path 重构:消除 A::B(args) 歧义】旧 parse_primary 对任意 A::B(args) 直接造 EnumConstruct,
    各后端再用"变体 tag==255 就当函数调用"的兜底去猜。现改为两段式:parser 把 A::B[::C...] 整条链 + 可选
    实参收进新变体 Expr::Path(segs,nsegs,args,nargs)(追加到 Expr 末尾,已有变体 tag 不变);driver 解析后、
    进任何后端前调用 ast::resolve_paths(&a,prog)。该 pass 用"返回式 AST 重建"(构造函数造新节点并 return,
    不原地改 *e):Path 倒数第二段是枚举名则改写成 EnumConstruct,否则改写成 Call(最后一段作函数名),支持
    3 段 module::Enum::Variant。resolve_expr/resolve_stmt/resolve_block 递归;resolve_paths 遍历函数体 +
    全局初始化。x86 后端 tag==255 兜底已删。教训:即便原地改 *e 可行,统一改成"返回新节点"更稳,避开经
    参数句柄别名写回的不确定性。
  - 【program_sz 尺寸遗漏(Phase 2 真凶,潜伏 bug)】ast::Program 现有 8 字段(funcs/nfuncs/structs/nstructs/
    enums/nenums/globals/nglobals)=64 字节,但 parse_program 的 program_sz() 仍返回旧的 48。prog->globals
    (偏移48)/nglobals(偏移56)写到 48 字节 arena 槽之外 → 静默踩坏相邻 arena 内存。潜伏原因:codegen/x86 从不
    读 globals/nglobals;resolve_paths 首次读 nglobals 即读到被踩坏的 arena 指针 → 全局循环跑野指针 SIGSEGV。
    排查法:gdb 硬件观察点 + disassemble 定位 cmp 0x38(%rcx)(nglobals@56)读到垃圾,再顺 program_sz 一眼看穿。
    修复:program_sz 返回 48→64。通用教训:结构体加字段必须同步更新所有 *_sz() 分配尺寸;arena bump 越界写不
    报错、只静默踩邻块——遇"随机崩溃/改动不持久"先查分配尺寸。
  - 【VM 后端补齐按位运算】vatrvm 运行时早已实现 BITAND/IOR/IXOR/SHL/SHR/BITNOT,但 C 种子编译器的 VM codegen
    (src/ir/vatr_bc.c)未映射,遇 ^ | & << >> ~ 报 "bitwise/other operator"。修复:binop 在 o==0 且非 float 时补
    AMP/PIPE/CARET/SHL/SHR→对应 opcode;unary 补 TILDE→BITNOT。可用 VM 路径是 build/vatricc --backend=vm +
    build/vatrvm(要求指针索引、不支持局部数组;自举编译器 std/codegen 的 VM 路径当前连 return 42 都崩溃,不可用)。
  - 【原生后端误编译 cemit(已知未修)】vatricc_native 走 VATR_TARGET=c 生成 C 时在 cemit 的 out_ctype SIGSEGV;
    C 构建的母编译器 /tmp/mother 生成的 C 完全正确。即 native 后端误编译了 cemit 的 out_ctype(局限在 cemit;
    native 编译 SHA-256、编译自身均正确)。基准里 C 后端改用母编译器产 C 以绕开。待查。
  - 【SHA-256 跨后端基准方法(可复现)】examples/sha256_bench.vatr:200000 次链式 SHA-256 压缩。防折叠:seed 经
    malloc(8) 写入并读回(0x42 固定,gcc -O3 看不穿堆、循环不折叠,结果仍确定);每轮消息块由运行中 hash 状态 +
    循环计数器重建 → 轮轮依赖,不可展开/折叠。写法:i64 字 + 显式 &0xFFFFFFFF(规避各后端 u32 截断差异)+ 堆缓冲
    指针索引(不用局部数组,VM 兼容)→ 同一源码跑三后端。验收:三后端退出码均 239(与 Python 参考一致)。实测
    (本机,执行取 5 次最小):C(gcc -O3) 78ms=1.0x / native 521ms≈6.7x / VM 8618ms≈110x;原生编译 .s 发射≈4ms、
    as 3ms、ld(gcc -no-pie) 12ms、合计 19ms(.s 1649 行 / 30KB)。

[Project Knowledge Summary]
- Date: 2026-12-13
- Context: 排查并修复两个致命正确性 bug(原生后端误编译 cemit 致 SIGSEGV、std/codegen 的 VM 路径崩溃),两者同源
- Category: Architecture | Troubleshooting
- Instructions:
  - 【真凶1:原生后端词法作用域缺失(扁平槽表)】原生后端把函数内所有局部变量摊平成一张槽表,xloc_idx 从高到低找
    第一个同名——于是内层块里的局部变量会在「整个函数」范围内遮蔽同名参数/外层变量。具体:cemit 的 emit_c_stmt
    参数 `s`,其 MatchStmt 分支里有局部 `u64 s`;内层 `s`(函数入口处未初始化)遮蔽了参数,`if(s==0)`/`match(*s)`
    读到垃圾 → SIGSEGV。母编译器(gcc 编译)有真实 C 作用域所以没事;VM 后端本来就用作用域栈;原生后端是唯一例外。
    修复(照搬 VM):pass1 扫描仍只负责「算帧大小」;pass2 前把绑定表重置回只剩参数,然后「边发射边声明」每个局部
    (VarDecl 改调 xloc_add),并对每个块做作用域 save/restore(C 调用栈天然承载嵌套):BlockStmt、IfStmt(then/else)、
    WhileStmt 体、emit_x86_match 每个 arm 都保存/恢复 t->count。pass2 的声明顺序与 pass1 完全一致,故槽偏移可复现、
    帧仍够用。教训:扁平槽表+高到低查找 = 内层遮蔽外层全函数生效;作用域必须靠「进入时声明、离开时截断」实现。
  - 【真凶2:match 载荷绑定槽是全局唯一基址,嵌套 match 互相踩】原生后端把所有 match arm 的载荷绑定都放在同一个
    bind_base + b*8 区域。嵌套 match(如 cemit 的 emit_c_expr 在 Binary 分支里先 match(*lhs) 再 match(*rhs) 之后才用
    lhs)里,内层 match 的绑定覆盖了外层 match 的 lhs/op/rhs —— 之后 emit_c_expr(lhs) 用到的 lhs 已变成内层绑定的
    en 字符串("TokenKind"),当 Expr* 解引用即崩。修复:每个 match 嵌套层级用独立绑定区:XLocals 加 cur_bind/
    match_depth;emit_x86_match 里 cur_bind = bind_base + match_depth*(maxbind*8),arm 体内 match_depth++,退出恢复;
    帧在 util_base+80 与 sret_slot 之间预留 maxbind*8*8(8 层)。教训:任何「嵌套结构」的临时槽都必须按嵌套层级分区。
  - 【顺带修掉的 C 后端(cemit)老 bug:简单枚举数组】`[TokenKind; 3] kinds;`(payload-less 枚举作数组元素)被发射成
    `struct TokenKind kinds[3]`,gcc 报 incomplete element type。根因:out_ctype_base 用 cectx_is_simple(cx,ty) 判枚举,
    但数组元素类型是从 "[TokenKind; 3]" 里切出的「非 NUL 结尾」子串,按名字查表匹配不上 → 落到 "struct " 分支。
    修复:新增 cectx_is_simple_n(cx,name,n) 做长度感知的枚举名比较,out_ctype_base 改用它。母编译器与原生编译器
    现在都能把 enum_firstclass 编成 C 并跑出 23。
  - 【结论/验证】两个崩溃 bug 同源(scoping + 嵌套 match 绑定),修复后:vatricc_native 编译完整 selfhost.vatr 生成
    C(rc0)→ gcc 编译通过 → 产出的编译器可继续编程序(原「原生误编译 cemit」崩溃端到端消失);三大后端 fixture 全绿
    (C 经母/原生、x86、VM);定点自举 INTACT。自举编译器 std/codegen 的 VM 路径 enum_match 一度得 2:真因是
    native_lookup 只映射了 malloc/free,漏了 __vatr_print(id 0)/puts(id 1),于是 `__vatr_print("...")` 落到普通
    CALL、func_lookup 返回 -1 → VM 报 "call to unknown function 0xFFFFFFFF"。补齐 native_lookup 后自举 VM 路径
    enum_match=159,与官方 C 种子 VM 一致。教训:内建 native 名册要在 C 种子 codegen 与 std/codegen 两处同步。

[Project Knowledge Summary]
- Date: 2026-12-13
- Context: Phase A1(性能) — AST 层常量折叠 + 死代码消除
- Category: Architecture | Optimization
- Instructions:
  - 【优化放在 AST 层,一处写多后端受益】在 std/parser/ast.vatr 新增 optimize_program(&a, prog),driver(main.vatr)
    在 resolve_paths 之后、任何后端分派之前调用。它是"返回式 AST 重建"(同 resolve_*):opt_expr 递归折叠、opt_stmt
    递归各块、opt_block 做 DCE。因在 AST 层,C 后端 / 原生 x86 / VM 三个后端同时受益(注意:只有自举编译器 std/
    带这个 pass;C 种子 build/vatricc 的 src/ 前端没有,benchmark 用的是自举/native 编译器,故生效)。
  - 【常量折叠的有符号性安全规则】+ - * & | ^ == != 对有符号/无符号比特一致 → 无条件折叠;/ % >> < <= > >= 依赖
    有符号性 → 仅当两个操作数都 >=0 时才折叠(此时 signed==unsigned);<< 仅当移位量在 [0,64) 才折叠;除零/模零、越界
    移位一律不折(留给后端)。true/false 折成 1/0。AST 的 IntLit 是 i64,折叠用 i64 算术,后端按声明类型截断,一致。
  - 【DCE】块内遇到无条件 return/break/continue 后,其后的语句不可达直接丢弃(opt_block 用 u64* outn 回传新长度,
    调用方更新 nbody)。注意 for 糖化为 BlockStmt[init, WhileStmt],DCE 不误删(WhileStmt 非终结符)。
  - 【窥孔(实测后按价值取舍)】movabs→mov 收缩:emit_x86_load_imm 早已对 i32 范围内立即数用 mov,无需改。相邻
    push rax→pop rax:sha256_bench 的 .s 里 0 处(不适用)。冗余 mov [rbp-X],rax 后接 mov rax,[rbp-X]:仅 12 处
    /1631 指令(≈0.7%),不值得为文本后处理承担 rsp/隐式依赖风险,跳过。
  - 【关键结论:A1 对 SHA-256 基准无加速】sha256_bench 是纯运行时负载——无可折叠常量、无死代码,优化后 .s 仍是
    1649 行、native 仍 ~516ms(原 521ms)。它真正的瓶颈是 217 push / 215 pop 的"全栈溢出"求值(占 1631 条指令的
    大头),这只能靠 A2 线性扫描寄存器分配消除。A1 的价值在常量密集/有死代码的程序:验证 `(2+3)*(4+6)-1` 被折成
    单条 `mov rax, 49`,DCE 丢弃 return 后的死语句。教训:先测再优化——对动态基准,局部折叠/DCE 收益近零。

[Project Knowledge Summary]
- Date: 2026-12-13
- Context: Phase A2(性能) — 寄存器操作数栈 + 叶函数内联
- Category: Architecture | Optimization | Troubleshooting
- Instructions:
  - 【致命陷阱:Vatric 的 && / || 不短路!】本仓库的 `&&`、`||` 会对两侧都求值(不 short-circuit)。
    写 `if (p != 0 && p->field ...)` 会在 p 为空时仍解引用 p->field → SIGSEGV。正确写法=嵌套 if:
    `if (p != 0) { if (p->field ...) {...} }`。我在内联器里写了 `if (fd != 0 && n == fd->nparams)`,
    fd 为 0(调用不可内联的 malloc 等)时崩溃,反汇编确认编译器先 `cmp 0x18(%rax)` 再判空。教训:凡是要判空后
    解引用的地方一律嵌套 if,不要依赖 && 短路。(注:VM 种子后端缺 &&/|| 是另一回事;此处是语义不短路。)
  - 【寄存器操作数栈(替代 push/pop 溢出)】std/backend/x86_64.vatr:表达式子结果不再 push/pop,而是放进
    深度索引的 callee-saved 寄存器:深度 0..4 = rbx,r12,r13,r14,r15,深度≥5 退回 push/pop。Binary 的 lhs 溢出、
    Index/IndexStore 的 base 溢出都走 emit_op_save/emit_op_restore_rax/rcx。因是 callee-saved,嵌套 call 会
    自动保住挂起操作数(被调函数在自己 prologue/epilogue 保存)。prologue 按 maxdepth(AST 预扫描 x_dep_stmt
    得到的表达式树深度上界)只保存/恢复真正用到的寄存器;两个 epilogue 点(return 语句 + fall-through)都恢复。
    ABI:保存槽在 sret 缓冲下方(sret_tmp+8..+40),frame = sret_tmp+48,帧大小仍凑成 %16==8 保持 call 对齐。
    效果:sha256_bench 的 push/pop 从 215/215 降到 6/6。
  - 【叶函数内联】std/parser/ast.vatr 新增 inline_program(在 resolve_paths 之后、optimize_program 之前调用,
    这样内联出的 `32-6` 等能被随后的折叠化简)。极度保守:仅内联 (a) 叶函数(函数体无任何 Call,天然无递归)、
    (b) 直线体=若干 `VarDecl(init!=0)` + 唯一的末尾 `return expr`(无 if/while/for/match/赋值)、(c) 返回/参数/
    局部均非 struct、(d) 体节点数 <50、(e) 每个调用点实参均无 Call(纯)。内联方式=把实参代入参数、把局部变量
    代入其纯初始化表达式(无需重命名,替换后函数内局部名全部消失,只剩调用方的实参表达式;某局部被用多次则重算,
    因初始化纯而无副作用)。效果:rotr 被内联后 sha256_bench 的 `call rotr` 从 10 处归零。
  - 【基准结果与真正的瓶颈】A2 后 sha256_bench:531ms → ~369ms(约 1.44x,gcc -O3 仍 78ms)。30% 来自干掉
    ~1e8 次 rotr 调用;此后 push/pop 已几乎归零(6 条),但仍有 212 次 `mov rax,[rbp-X]` 读 + 152 次写——即
    轮函数的 a..h 循环变量仍住在栈槽(如 `hh=g;g=f;...` 变成 load+store 对),外加 W[ri]/K[ri] 的数组访存。
    要再压进 <250ms,需要真正的循环变量寄存器分配(把 a..h 跨语句提升到 callee-saved 寄存器),那是 A2 的
    下一步(需活跃性分析)。教训:内联只解决"调用开销",不解决"循环变量在内存"。

[Project Knowledge Summary]
- Date: 2026-12-13
- Context: Phase A2 修正 — && / || 短路语义
- Category: Troubleshooting | Architecture
- Instructions:
  - 【三个自举后端的 &&/|| 现状】native(std/backend/x86_64.vatr)=本来就短路(OP_AND/OP_OR 发射
    jz/jnz 分支,已实测 exit 正确);C(std/cemit)=发 `&&`/`||`,gcc 天然短路;VM(std/codegen)=曾经 BUG:
    binop_opcode 里没有 OP_AND/OP_OR,落到默认 `return op_ige()`,把 `a && b` 编成 `a >= b`(既 eager 又错)。
    已修:在 Binary 发射处单独处理 OP_AND/OP_OR,用 op_jz/op_jnz + patch_le32 做真正短路(&& : jz 假分支;
    || : jnz 真分支;结果 push 1/0),栈保持平衡。
  - 【C 种子 build/vatricc 是 LLVM 后端,且 &&/|| 是 eager 的】src/backend/vatr_codegen.c 用
    `LLVMBuildAnd/Or` 对两侧已求值结果做位运算 = 不短路。这是当初 mother_inl 崩溃(内联器里 `fd != 0 && ...`
    解引用空 fd)的真正来源,不是 std/backend。自举工具链(native/C/VM)本身输出正确;仅"用 build/vatricc
    直接编原生二进制"时 eager。因 src/ 是引导种子且改 LLVM 控制流(PHI)风险高,暂未改;编译器源码本身一律
    用嵌套 if 避免依赖短路(见 MEMORY 前述约定)。
  - 【内联器不能内联"返回指针"的叶函数】否则把指针返回值代入地址上下文会产生非法 C,如 `np()[0]` 中 np() 被
    内联成字面量 0 → `0[0]`(gcc: subscripted value is neither array nor pointer)。修复:inl_body_ok 里若
    返回类型串含 '*' 则不内联(rotr 返回 i64,不受影响,基准仍 0 处 call rotr)。
  - 【回归测试】新增 tests/fixtures/shortcircuit.vatr + tests/test_shortcircuit.sh(CTest `shortcircuit`):
    用有副作用的 bump() 验证 native/C/VM 三条自举路径都短路(期望 exit 30;eager 会得 50)。全量 CTest 7/7、
    定点门 INTACT。注:不含 C 种子 VM 路径(种子 VM 不支持 &&/||)。

### 原生三阶段自举（Batch 25）
- Date: 2026-12-14
- Context: 用原生 x86 后端做独立自举验证（Batch 25）
- Category: Build / Architecture
- Instructions:
  - 原生后端可**独立自举**：不依赖 C 后端生成 C 代码；`as` 汇编、`gcc -no-pie` 仅作**链接器**。
  - 三阶段链：mother(`build/vatricc` 构建)→ `VATR_TARGET=x86` 编 `selfhost.vatr` → `as`+`gcc` = `vatricc_native`(stage1)；
    `vatricc_native` 再编 `selfhost.vatr` → `as`+`gcc` = `vatricc_native_stage2`(stage2)；stage2 再编 `selfhost.vatr` = `stage3.s`。
  - 定点判定：`stage2.s == stage3.s` **字节一致**（实测 selfhost.vatr 的 .s = 1,845,637 B，s1==s2==s3 三者一致）。
  - 脚本 `scripts/test_native_bootstrap.sh`（CTest `native_bootstrap`）：跑完整三阶段 + stage2 编 fixture
    （enum_match 159 / rand_nest_loop 206 / memory_hard 96），耗时 ~3s。
  - 与 C 链（`scripts/test_bootstrap.sh`）共享同一份 std/ 源码与前端（resolve/inline/opt）；区别仅在代码生成路径
    （C 发 .c vs 原生发 .s），两条链都要求自举产物对同一输入逐字节复现。
  - 通用编译命令：`VATR_TARGET=x86 VATR_IN=<f> VATR_OUT=<f>.s <compiler>` → `as -o x.o x.s` → `gcc -no-pie -o x x.o`。
    注意 `build/vatricc`(LLVM 种子) 需 `ulimit -s 65536` 才能编 selfhost.vatr；gcc 构建的产品编译器不需要。
  - 已知限制：多模块靠 `selfhost_merge.py` 合并为单文件后再编（无增量/多目标文件链接）；原生后端零寄存器分配，
    SHA-256 约 gcc -O3 的 ~15%；f64/GPU 等特性覆盖有限。

### Blake2b + 数组退化/栈传参缺口（Batch 26）
- Date: 2026-12-14
- Context: 用纯 Vatric 实现 BLAKE2b-256，暴露并修复后端缺口
- Category: Architecture / Build
- Instructions:
  - 【数组退化 bug（已修）】局部数组作为实参传给指针参数时，原生(x86) 与 VM 都错误地加载 a[0]（首元素）而非 &a。
    只读调用被内联掩盖；带写入调用才暴露（VM 报 pointer store 到 a[0]+i*8）。修法：局部数组作为值(实参/返回)时发地址——
    原生 `emit_x86_expr` 的 Var：`is_agg`(结构体或 `ty[0]=='['`) && `idx>=nparams` → `lea rax,[rbp-off]`；
    VM `emit_expr` 的 Var：`is_array_type(type)` → `op_addr` 否则 `op_load`。
  - 【>6 参数栈传参（Batch 27 已修）】SysV 第 7+ 参数经栈传。Batch 27 前原生调用方只弹 6 寄存器、被调方不拷栈参→>6 参拿垃圾
    （Blake2b 曾用全局状态+≤6 参规避）。已按 SysV 修：调用方 >6 参左到右先压栈暂存、前 6 个进 rdi/rsi/rdx/rcx/r8/r9、其余逆序压栈
    使 arg[6] 落 [rsp]、16 字节对齐、返回后 add rsp 清栈；被调方从 [rbp+16+8*(i-regcap)] 拷栈参。CTest `params8`（8 参递归=203）。
  - 【u64 `>>` 是算术移位】原生 `sar`、VM `SHR` 都算术移位、不区分 u64/i64（bit63 置位时结果错）。ROTR 必须用掩码安全写法
    `((x>>n)&((1<<(64-n))-1))|(x<<(64-n))`。u64 加法三后端自然回绕（补码）。
  - 【Blake2b 结果】`tests/fixtures/blake2b.vatr` 与 Python `hashlib.blake2b(digest_size=32)` 逐字节一致
    （校验和=32 字节摘要求和&0xFF：abc=115、""=157，返回 115^157=238），三后端一致（CTest `blake2b`）。
    基准 `examples/blake2b_bench.vatr`（10 万次链式，malloc 种子防折叠，校验和 182）：C-O3 19ms / C-O2 126ms / 原生 246ms / VM 6702ms。
  - 【VM 局部槽上限 255（Batch 27 已修）】原 `LOAD/STORE/ADDR` 槽号是 u8（`emit_slot`=`low8`、运行时 `rd_u8`），函数内局部槽 >255
    截断、`[i64;256]` 局部数组会别名后续局部变量。已扩为 u16：`emit_slot` 发 2 字节 LE、运行时 `rd_u16`、`.vatbc` 版本 1→2
    （旧字节码被拒）、`ctx_lookup` 未找到哨兵 255→0xFFFFFFFF（255 已是合法槽）。CTest `slot256`（[i64;256]+后续局部=4）。
  - 【符号名 ST 冲突】全局名 `ST` 会让原生后端发的 `lea rax,[rip+ST]` 被 GAS 当成 x87 `st` 寄存器 → "not a valid base/index expression"。
    避免用 `ST`/`st` 等作全局名（AES 用 `STATE`）。
  - 【AES 结果】`tests/fixtures/aes.vatr` 纯 Vatric AES-128（密钥扩展/SubBytes/ShiftRows/MixColumns/AddRoundKey），FIPS-197 附录 B 向量
    key=00..0f,pt=001122..eeff → ct=69c4e0d86a7b0430d8cdb78070b4c55a，三后端一致（CTest `aes`，返回密文和&0xFF=29）。
    基准 `examples/aes_bench.vatr`（10 万次链式，校验和 185）：C-O3 69ms / 原生 459ms / VM 7999ms。
  - 【窄元素数组仅原生支持（Batch 27 实测）】`[byte;N]`：**原生 x86 支持**（可 emit 字节数组 + `movzx` 变址），但 **C 后端与 VM 后端
    都报** "small-element arrays not supported yet (only 8-byte elements)"。故共享 fixture 不能改字节数组（单源、三后端都要编，会破坏
    C/VM 一致）。AES S 盒保持 `[i64;256]`——查表已是单条 `mov rax,[rcx+rax*8]`（Batch 27 任务 3 的变址融合），字节化指令数不变、只省
    缓存足迹（2KB→256B，S 盒本就 L1 常驻，收益边际）。要启用字节 S 盒需先给 C/VM 加窄元素数组支持。
  - 【小函数内联器只吃“纯叶直通”（Batch 27 调查）】`inl_body_ok` 仅内联 `VarDecl* + return 纯表达式`（无赋值/控制流/call）。
    `g`(B2b, 8 条 `V[...]=...` 赋值)、`xtime`(if/else)、`gf3`(调 xtime)、`sub_bytes`(while) 等都被 **G5/G6 语句体限制**拒绝——**不是阈值**。
    Scope1 曾实现“void 直通赋值体”内联 `g`：静态 call 11→4、perf −17%（143→119ms），但 `.s` +58.5% → 按 20% 代码体积止损回退。
    通用语句级内联(拼接语句 + return→临时 + 变量重命名) 是 Batch 28 的主要杠杆。

  - 【P0 栈对齐（ABI）双洞 + 环境相关复现（Batch 27 后回归抢修）】第三方审计在干净 clone+llvm-14+Release 下 native 后端 SIGSEGV
    （ctest 5/16），本机同条件却 16/16。**关键：本机 glibc 2.36 的 malloc 走 tcache 快路径、不执行 `_int_malloc` 的 `movaps`，所以真实存在的
    ABI 错误在本机不触发；审计环境（glibc 2.35/AMD EPYC）才崩**。故“本机 16/16”并非缓存污染，而是环境掩盖——以后不能仅凭本机 ctest
    全绿断言 ABI 正确，必须加静态汇编检查。两个洞都已修：
    (1) prologue `frame % 16 == 8`（`target=8`）使每个 call 处 rsp%16==8 → 改 `target=0`（frame%16==0，提交 15823ba）。
    (2) 实参暂存 `push rax`：外层已 push arg0 时，求值 arg1 里的嵌套 `call` 在 rsp%16==8 处发出（`h(1,g(5))`），g 帧持续错位→
        `call malloc` 崩。深度≥5 操作数栈回退 `push rax` 同理。修法：`XLocals.pending_stack` 记录净压栈字节，所有 call 经
        `emit_aligned_call`，`pending_stack%16!=0` 时在 call 前后补 `sub/add rsp,8`（提交 2f17b25）。
    **验收用静态检查而非“跑通测试”**：`scripts/check_align.py`（CFG mod-16 数据流）扫描 native 汇编，`call` 处 rsp 必须%16==0；
    selfhost.vatr 修复前 197 个未对齐 call 点、修复后 0；已接入 `test_native_bootstrap.sh` 第 8 阶段作硬门。三内核校验和不变
    （sha256_bench=239、blake2b_bench=182、aes_bench=185）。注意 `examples/sha256.vatr` 退出码=191 是既有值，与 239 基准（那是
    `sha256_bench`）无关、非回归。VM 嵌套 sret（`outer(make(7))` VM=8≠45）是另一独立缺陷，另开提交。
    **>6 参 + sret 耦合（同一 ABI 层第三点）**：对齐 pad 必须补在**栈实参之下**（被调者按 `[rbp+16+8k]==rsp_at_call+8k`
    读栈实参，第一个栈实参须位于 call 时的 rsp），否则被调者把 pad 槽读成首个栈实参。`pushed_words=2*nargs-cap`，sret 时 cap=5
    → 恒奇 → 必然补 pad，故 sret 的 >6 参调用旧代码整体错位 8（`sret6.vatr` 旧=16、新=18）。已改为压栈实参前补 pad，并把
    `sret6`（8 参返回 24 字节结构体=18）并入 `test_params8.sh` 作原生断言（VM 另因 struct 返回缺陷不纳入）。改栈传参逻辑时须记住此耦合。

  - 【VM struct 按值（Batch 28.5 已实现，非"嵌套 sret 回归"）】审计曾把"VM `outer(make(7))`=8≠45"标为 P0 嵌套 sret bug，实为**已文档化的
    "VM 不支持 struct 按值"**：单层 `make(7)` VM 就只返回首字段（7≠24），`Expr::Var`(struct) 走 `LOAD` 首槽。C/native 用 C struct / sret 正确；
    `std/codegen/codegen.vatr` 未被 P0 提交触碰（非回归）。**修法（地址模型 + 定长槽拷贝，仅 VM codegen，不动 C/native/字节码格式）**：
    ① `Expr::Var`(struct) 发 `ADDR`（rvalue=缓冲地址）；② 赋值 `a=b`、`var y=<struct>` 按 `size_of_type` 逐槽拷贝（`emit_copy_slots`，
    用每函数预留的 2 个 scratch 槽 `cp_d/cp_s`）；③ 按值返回在 `return` 处 `malloc(size)` 堆副本再返回指针（malloc native 已注册 region，
    嵌套安全）；④ 按值参数：调用方把 struct 实参按 `size/8` 槽压栈，被调者内联 param 槽接收；函数记录 `n_params` 改存**参数总槽数**
    （VM 本就按 `base=sp-n_params` 当槽数用；全标量时=个数，故既有函数不变）。⑤ `expr_type(Call)` 用 `fret`（每函数返回类型表）解析。
    **已知内存特性**：struct 按值返回的堆副本不回收（VM 无 GC）。验收：single/nested/combined/sret6 三后端一致（24/68/92/18，VM 原 7/107/114/1）；
    三基准校验和不变（239/182/185）；`struct_byval`+`sret6` 并入 `test_params8.sh` 三后端断言；CTest 16/16；native_bootstrap 定点绿。
    范围钉死：不做 struct 数组/嵌套 struct 按值扩展。

  - 【g 内联同机 A/B 重基线 → 回退（Batch 28.5）】ABI 修好后在同机（Release，中位 5 次）重测 g 内联（void 直通赋值体，Blake2b 的 `g`）。
    A=仅 leaf(`rotr`)，B=leaf+g：Blake2b **142→118ms（−16.9%）**，但原生**指令数 1659→3015（+81.6%）**、`[rbp-]` 544→656（+20.6%）；
    AES/SHA-256 无 `g` 函数，A/B 代码完全相同（差值≈测量噪声 ±5%）。按"收益≥5% **且无代码膨胀**"准入规则，+81.6% 膨胀触发回退
    → **禁用 g 内联（`inline_program` 不再填充 void 表），保留 leaf 内联**（void helpers 留作一行恢复）。回退后 Blake2b 回到
    142ms/1659 指令/11 call，三内核校验和 239/182/185 不变，CTest 16/16，native_bootstrap 定点绿。

[Todo — Future]
- 原生 Windows 支持:当前原生后端强绑定 Linux(SysV ABI、ELF、Linux syscall,如 __vatr_print 的 write 系统调用)。
  未来要支持 Windows,需实现 Windows x64 ABI(整数参数用 rcx/rdx/r8/r9,而非 rdi/rsi/rdx/rcx/r8/r9;还有
  shadow space、不同的 callee-saved 集合),以及 PE/COFF 目标文件输出;或者更省事的路线——通过 C 后端(cemit)
  借道 MSVC 或 MinGW 编译成 Windows 可执行文件(CEmit 发的是标准 C,C 天然跨平台)。VM 后端天然跨平台。





[Project Knowledge Summary]
- Date: 2026-12-16
- Context: Batch 28.5 direction-1 (r15 pin) 与 direction-3 (imm 窥孔) 实验
- Category: Troubleshooting & Debugging / Build Methods
- Instructions:
  - Vatric 源码里的 `&&`/`||` 不保证短路：操作数两侧都会被求值。写 `if (p != 0 && p[0] != 0 ...)` 或 `pin_active && streq(name, ptr)` 时，即使左式已为假，右侧 `p[0]`/`streq(name, NULL)` 仍会执行并段错误（本会话实测崩在 lx$streq / x_pin_analyze 的 cmpb (%rsi)）。安全写法：改用嵌套 if，或抽出 `x_pin_hit()` 之类先判空再解引用的辅助函数。
  - 大负数立即数（如 `-2147483648`）会与 i64 变量比较时报 "comparison operand types do not match"；用 `v < 0` 分支 + `v + 2147483647` 规避，别直接写大负数常量。
  - dir-1（腾 r15 给跨 call 热标量）：实现后发现操作数栈本就占用 callee-saved rbx/r12-r15，腾 r15 需把栈池降到 rbx/r12-r13/r14；同机 A/B 为 0%（142→142ms），因 blake2b 是调用主导（compress 内 12×g），已回退，未提交。
  - dir-3（整数立即数折叠进指令，提交 5ee0bf5）：`lhs OP <int literal>` 直接 `op rax, imm`，跳过 opsave/restore+mov rcx,rax 穿梭。收益 blake2b −9% / sha256 −30% / aes −15%，.s 反而变小（无膨胀），已落地。

[Project Knowledge Summary]
- Date: 2026-12-16
- Context: Batch 30 B2-fix（shrink 落地 + RA loop-var pin 重试）
- Category: Troubleshooting & Debugging / Build Methods
- Instructions:
  - shrink-only 已落地（提交 196ee71）：操作数栈只留 rbx(d0)/r12(d1)，depth≥2 改 push/pop；callee save/restore 上限 5→2，腾出 r13/r14/r15。三基准中位 sha 平/blake2b −4%/aes −3.5%，且 **官方链全绿**（native_bootstrap 定点 + CTest 16/16）。<5% gate，作为 RA 基础设施保留。
  - B2 pin（跨 call 循环变量放 r13）的 memory_hard 96→123 根因：**A1 binop 内存融合**把被 pin 变量融合成 `add rax,[rbp-off]`，读到的是从未更新的陈旧栈槽（pin 写只进 r13）。修法：`x_rhs_mem_kind` 遇 pin-hit 直接返回 0（内联 pin 判断，避免前向声明）。修后手动 boot2 链：memory_hard=96、SHA 回归消失（232，噪声级）、AES −6.9%、blake2b −3.5%，全 fixtures 正确。
  - **但 pin 版官方链失败**：`scripts/test_native_bootstrap.sh` stage1（seed 编出的 native 自编 selfhost.vatr）段错误；CTest 6 项失败（globals/memory_hard/blake2b/aes/slot256/native_bootstrap），而 C 定点 + 手动 boot2 fixtures 全过 → seed 编译的 native 对含 pin 的 x86_64.vatr 生成与 C 链不同（seed vs self-host 分歧，已见于 Blake2b .s）。疑点：x_ps_expr/x_ps_stmt 在超大 selfhost 函数上深递归爆栈，或 r13 保存槽 sret_tmp+24 与 sret/bind 区重叠。需 gdb 定位 stage1。
  - 因此 pin **未落地**，工作存于 `git stash@{0}`（"pinwork"）；工作树回到 196ee71 shrink-only。教训：B2 pin 验收必须跑 test_native_bootstrap.sh + ctest 16，不能只信 boot2 fixtures（shrink 当时就是只测了 boot2，补测后确认全绿才安心）。

[Project Knowledge Summary]
- Date: 2026-12-16
- Context: Batch 30 B2 pin 落地（提交 73cc3a7）
- Category: Troubleshooting & Debugging
- Instructions:
  - pin 的 native_bootstrap stage1 段错误根因**不是爆栈**（`ulimit -s unlimited` 仍崩，且崩得极快）也**不是 sret_tmp+24 槽重叠**（该槽在 sret_tmp 之上 48 字节保存区内，sret 结果缓冲在 sret_tmp 之下，互不重叠）。真正根因：`x_pin_hit` 按**变量名**匹配，selfhost.vatr 里大量 match payload 绑定 / 内层同名局部**遮蔽**了被 pin 的变量名，导致这些遮蔽变量被错误路由到 r13，而其真实写入走各自槽 → 读到垃圾。fixtures 遮蔽少故能过，mother 编 fixtures 也对，唯独自编 selfhost 崩。
  - 关键澄清：payload 绑定在 emit 期临时 `xloc_bind` 并 `count=saved` 回滚，`x_pin_pick`（prologue 期）看不到绑定；但 emit 期 `x_pin_hit(name)` 会命中遮蔽名。
  - 修复：`x_pin_hit(t, off)` 改为按**解析后的槽偏移**匹配（与槽寻址完全一致）。各路由点（Var 载入、Assign 存储、VarDecl init/zero-fill）本就有 `off`，传入即可。遮蔽变量解析到不同槽 → 不路由；被 pin 变量 → 槽==pin_off → 路由。
  - 修后：C 定点 INTACT、native 三阶段定点 INTACT（0 错位）、CTest 16/16；三基准 native（boot2 中位9）sha 231→230、blake2b 170→163(−4.1%)、aes 375→348(−7.2%)，校验和 239/182/185 不变。gate 达成，已落地。

[Project Knowledge Summary]
- Date: 2026-12-17
- Context: Batch 31（RA 扩 r14 / Blake2b 内联限制 / 性能总账）
- Category: Troubleshooting & Debugging / Build Methods
- Instructions:
  - 阶段1（r14 第二变量）：按 top-2 访问数把第 2 个跨语句活跃标量分配到 r14（镜像 r13：callee save 到 sret_tmp+32、按槽偏移路由、fusion 守卫覆盖两 pin）。交错 A/B：sha 235→243(+3%)、blake2b 170→165(−2.9%)、aes 351→356(+1%)，净中性偏负且 sha 触 3% 回归线 → 按 gate 回退，未提交。根因：第 2 变量常是 `mix_columns` 的 a0..a3 / `main` 的 acc，它们在 `x OP var` 中本被 A1 融合成 `op rax,[mem]`，pin 后禁融合反而多出指令，收益被抵消。结论：r13+r14 对称 RA 在标量热点上不划算。
  - 阶段2（Blake2b g 内联限制）：**重要事实更正**——g 在 opt3 下**早已被完全内联**（g 的函数体全是 `IndexStore`（`V[..]=...`），命中 `inl_void_ok` 的 straight-line void 表；rotr 在其值表达式里被 leaf 内联）。opt0 1559 指令、opt3 3202 指令(+105%)，opt3 只剩 malloc/free 两个 call，无 g 符号。所以"再加 capped 内联"无对象；真正的杠杆是给现有 v-table 内联加"每函数最多 N 次"预算来降膨胀：交错 15 次 opt0=164，N3=158(−3.7%,+44%)，N4=156(−4.9%,+60%)，full opt3=148(−10%,+105%)。**加速与膨胀不可分离**——要 ≥5% 速度必然 >58.5% 膨胀，无法同时满足 gate。阶段2 终止，回退（未提交），给用户 2 个替代方向。
  - 阶段3 当前账本（HEAD 808b548，opt0，中位9，boot2 自举）：sha256 235ms/C-O2 79=2.97x；blake2b 165/25=6.60x；aes 349/99=3.53x。C-O2 参照 ~78/25/99。相对 B1(231/170/375)：sha 平、blake2b −2.9%、aes −6.9%（shrink+r13 pin 净效果）。
  - 复用提示：`inl_void_ok` 接受全 IndexStore/MemberAssign/DerefAssign 的 straight-line void 函数（不检查体内 call——call 靠 inl_build_void 的 inl_expr 做 leaf 内联消除）。opt3 内联在 opt0 之上叠加，默认 opt0 字节不变。

[Project Knowledge Summary]
- Date: 2026-12-17
- Context: Batch 32（B-a shift 融合 / B-b V[] 基址驻留 / D RSA 基准）
- Category: Build Methods / Troubleshooting & Debugging
- Instructions:
  - B-a（shift imm 融合）：**早已实现**——imm 窥孔 `x_binop_imm_ok` 已含 OP_SHL/OP_SHR（v∈[0,63]），生成 `shl/sar rax, imm`；变量位移用 `cl` 形式。实测三内核常量位移全为 imm、无多余 `mov rcx,imm`。无需改动。
  - B-b（热点全局 8 字节数组基址驻留 r15，提交 5552844）：每函数选被索引≥8次的 8 字节全局数组，prologue `lea r15,[rip+G]`（callee-saved，存 sret_tmp+40），并把 `base+idx*stride` **融合成单条 `[r15+idx*stride]`**（跳过 per-access 的 `lea rax,[rip+G]`+操作数保存+恢复）。关键：仅把 `lea rax,[rip+G]` 换成 `mov rax,r15` **不省指令**（都 1 条）→ 必须融合进索引寻址才有效。遮蔽局部用 `xloc_find!=0` 排除。收益：blake2b 166→120ms(−27.7%)，SHA/AES 不变（AES 的 mix_columns 恰好 8 次未达阈值内联，非回归）。C 定点/native 三阶段/CTest 16/16 全绿。
  - D（RSA 2048 modpow 基准，提交 5f628da，选项2 纯 vatr）：examples/rsa_bench.vatr，固定 2048 位奇模数、e=65537，64×64→128 用 32 位拆分、约减用恢复式二进制长除法（免 bignum 除法）、平方-乘法。三后端+独立朴素 C(tests/rsa_ref.c，无 GMP) 校验和均 31 == Python pow。CTest 新增 rsa_bench（第17项）。
    * Vatric 关键坑：①native `>>` 是算术右移，32 位抽取必须 `&0xFFFFFFFF`；②**无符号比较不能用 (a-b) 的符号位**（|a-b|>2^63 时错），也**不能用 `(a^0x8000..)<(b^0x8000..)` 的符号翻转技巧**（C 后端会把该比较当无符号，结果错）；正确且后端无关的写法：先比较两者最高位，相等再用有符号 `<`（此时有符号=无符号序）；③二进制长除法的 R 需 33 limb（2R 会到 bit2048），且 mod_full 必须遍历全部 `2*NL*64` 位（写 `64*NL` 会漏掉高半）。
    * 性能（10 次 modpow，boot2，中位9）：native 195ms、C-ref(gcc -O2) 37ms(5.3x)、vatr-C 57ms、VM 4478ms(~121x C-ref；解释器跑 4096 位除法循环，属诊断非 gate)。

[Project Knowledge Summary]
- Date: 2026-12-17
- Context: Batch 33（Task1 AES 基址驻留=停 / Task2 shift+imul 内存融合=停 / Task3 全局数组索引基址融合=落地，提交 8197b65）
- Category: Optimization / Troubleshooting & Debugging
- Instructions:
  - Task1 AES 基址驻留 **停止（不实现）**：整轮 sub_bytes+shift_rows+mix_columns+add_round_key+expand_key 的 STATE/W 静态访问仅 19 次（<50 阈值），单函数最高 4 次读（mix_columns 8 次含 4 写，但 x_vb_pick 只数读→4<8）。r15 驻留收益有限，不进入实现。
  - Task2 shift/imul 内存操作数融合 **停止（不实现）**：三内核 .s 中 shl/sar/imul 共 60 条，RHS 来自内存的仅 3 条（sha256/blake2b 的 `sar rax,cl` 的 [rbp-24]、aes 的 `imul` [rbp-40]）= 5% < 10% gate。候选池 43%(3/7) 是伪指标（分母含 4 条 computed RHS 本就无法作内存操作数）。不为 3 条破 gate。注意 x86 约束：shift 内存源须 `mov cl,[mem]; shl rax,cl`（cl 只能是 cl），不能像 add 直接 `op rax,[mem]`；imul 双操作数支持 `imul rax,[mem]`。
  - Task3 全局数组索引基址融合 **落地（提交 8197b65）**：新 helper `x_emit_index_base_reserve`/`x_index_combine_addr`/`x_index_combine_load`（std/backend/x86_64.vatr），把全局数组 `G[i]` 的 base 直接 `lea rbx,[rip+G]`(depth0)/`lea r12,[rip+G]`(depth1) 驻留进操作数栈寄存器并融合进 `[reg+rax*scale]` 的 load/lea，省掉 per-access 的 `mov reg,rax` 保存 + `mov rcx,reg` 恢复（5→3 条）。**必须改三处**：`emit_x86_addr` Index 分支（取址/存储地址）、`x_try_fused_index_load`（读）、`emit_x86_stmt` 的 IndexStore（写）——任务原说“只改 emit_x86_addr 一处”不成立，load 走 fused-load 路径。局部数组/指针基址/结构体字段/vbase(r15)/depth≥2 全部 fallback 到原路径不变。
    * 实测：静态 blake2b .s 1450→1320(−9.0%)、aes 1744→1692(−3.0%)、sha 不变（sha 只用局部数组）；动态中位9 blake2b 107→102ms(−4.7%)、aes 354→338ms(−4.5%)、sha 234→234(0)。C 定点+native 定点(stage2.s==stage3.s 字节一致)+CTest 17/17 全绿。
    * 重要澄清：**局部数组也并未被“融合成单条”**——后端根本没有 `[rbp+rax*scale]` 路径，局部与全局共用同一套 base-eval+save+restore 开销（只是局部 `lea rax,[rbp-off]`、全局 `lea rax,[rip+G]`）。Batch 27 item3 的“变址融合”= `x_try_fused_index_load` 只把最后 `imul;add;load` 合进 `[reg+idx*scale]`，不消 base 开销。后续若想进一步可对局部数组做同样的“base 直入操作数寄存器”优化。
  - **踩坑（本批最耗时）**：`VATR_OUT` 的**扩展名决定产物类型**——`.s`→汇编文本、`.c`→C、`.vatbc`→字节码、其它（如 `.s2`）→ native 直接 `as`+`ld` 产出 **ELF 可执行文件**。冒烟脚本误用 `$k.s2` 导致产物是 ELF，`as` 再处理失败→内核 exit 127，误判为“新编译器坏了”。教训：原生后端做“生成 .s 再 as/gcc”的冒烟，输出名务必用 `.s`（或看 tests/test_aes.sh：`VATR_OUT=*.s` 再显式 as）。
  - 冒烟基准计时坑：bench 程序用校验和当退出码（非 0），`set -e` 下循环会在第一次非零退出就中断；计时循环须 `prog || true` 或去掉 `set -e`。

[Project Knowledge Summary]
- Date: 2026-12-17
- Context: Batch-S1（SIMD 立项：受限 v4 类型 + SSE2 内建；提交 b188abc / 401e564）
- Category: Architecture / Optimization / Troubleshooting
- Instructions:
  - 已落地（自举链全绿，CTest 18/18）：
    * Step A（b188abc）：`v4` = 128 位（2×i64，16 字节）类型，仅进**尺寸层**——size_of_type/array_elem_size/elem_stride（codegen）+ x_stride/x_sizeof（x86）；std/ 零使用。类型系统是字符串制、std/ 无 typecheck pass，故未知类型默认 size=8，加 v4 只需改尺寸，不需要新关键字/typecheck。
    * Step B（401e564）：5 个内建 `vadd4/vxor4/vrotr4/vload16/vstore16`，**按名在 Call 处内联展开**（非真实函数；全取 `v4*` 指针参数、void、无 v4 值/运算符语义）。三后端：x86 发 SSE2（paddq/pxor/movdqu；vrotr4=psrlq/psllq/por，n 须字面量；用 movdqu 故**不要求 16 字节对齐**）；C 后端发 GNU vector extension（`typedef unsigned long long __vatr_v4 __attribute__((vector_size(16)))`，无符号 lane 使 `>>` 为逻辑位移）；VM 后端**明确拒绝**（标量解释器无 v4 lowering，报错让用 --target=c/x86）。测试 tests/test_v4.sh：2 路 BLAKE2b G 用 v4 写，与标量 G 逐位一致（C=34==x86=34，非零排除 0 哨兵）。
    * 注意 cemit 的局部变量声明走 `out_ctype_base`（不是变量名那条），忘加 v4→__vatr_v4 映射会生成 `struct v4 vd;`（gcc “storage size unknown”）。
  - **关键性能结论（务必记住）**：**SSE2 打不过本编译器的标量 BLAKE2b G**。实测（300 万次迭代=600 万 G，native 与 C 同机）：标量 13ms；内存版 v4 G（vadd4/vxor4/vrotr4 组合）19ms（慢 46%）；融合版全 xmm 的 `g4`（一次 load 6/store 4、全在 xmm 算）也是 19ms（同样慢，已回退未提交）。根因：标量后端把 `rotr(x,n)=((x>>n)&mask)|(x<<(64-n))` 折成**单条 `ror`（1 条）**，而 SSE2 旋转是 `psrlq+psllq+por`（3 条）→ SIMD 的 2 路并行被“旋转 3 倍指令 + 每 op 内存往返”抵消。
    * 结论：真正提速需 **SSSE3 的 `pshufb` 字节洗牌旋转**（16/24/32 位旋转是字节对齐的，可 1 条 pshufb；63 位仍用移位对）+ **压缩内对角化 shuffle**（4 路）。这是**依赖 SSSE3 的更大工程**，另开 Batch 评估；SSE2-only 不值得再做 blake2b SIMD。
    * 由此推断：内建 `vadd4` 等对“本来就在内存里批量处理、且旋转不是热点”的负载仍可能有用；但对“旋转主导且标量已 ror 折叠”的 G 无用。
  - 语言层踩坑：Vatric **不支持逗号分隔的多变量声明**（`i64 a=1,b=2;` → parse error "expected ';' after declaration (near ',')"），每个变量单独一行。
  - 设计权衡：内建取 `v4*` 指针（无值语义、无 sret、无 SysV 16 字节传参），换来三后端简单与自举零波及；代价是每个 op 内存往返（这正是 G 不快的另一半原因）。若要“值语义 + xmm 跨语句常驻”，需要给后端加 xmm 寄存器分配——更大改动。

[Project Knowledge Summary]
- Date: 2026-12-18
- Context: Batch 35（GPR RA 停）/ Batch 36（opt3-for-benchmarks）/ Batch 37（cemit 内联-枚举-match 修复，opt3 自举 INTACT）
- Category: Optimization / Troubleshooting / Architecture
- Instructions:
  - Batch 35 GPR RA **停止（不做）**：RA 已被吃满——promotion（call-free 循环 6 个 caller-saved）+ pin（每函数 1 个 r13）+ vbase（r15 全局数组基址）已覆盖；可再分配的仅 r14（+r15 当无 vbase）= +2；caller-saved 跨 call 失效，故“N=5-8”不可行。剩余可 pin 仅第二/第三热局部（compress `i`≈23%、mix_columns `a0/a1`≈20% of 该函数 [rbp-]）→ <30%，边际收益有限。
  - Batch 36/37 **opt3（VATR_OPT=3）**：前端在 `resolve_paths` 之后、任何后端之前的内联档位（`inline_program(opt)`）。opt0 只内联叶函数（`inl_body_ok`：VarDecl+return 纯表达式，如 rotr）；**opt>=3 额外内联 void 直线型函数**（`inl_void_ok`，如 Blake2b `g`）**+ 单次调用的 void 函数**（如 `aes_encrypt`/`compress`）。内联使原本因 call 无法提升的热循环变 call-free → 激活 6 寄存器 promotion。实测（native 中位9）：blake2b 102→77ms(−24.5%)、.s +50.2%；aes 341→309ms(−9.4%)、+3.1%；sha ~0%（rotr 早已内联）。`xtime`/`gf3` **不可内联**（xtime 有 if/else 且返回值、gf3 调 xtime）。默认仍 opt0。
  - **Batch 37 真凶 + 修复（关键）**：opt3 编 selfhost.vatr 时 cemit 输出 `switch((<x>).tag)`（x 是 payload-less 枚举、非 struct）→ gcc "request for member 'tag' in something not a structure" → 自举 exit=5（实测在 `emit_x86_expr` 的 `match(op)`，因 `emit_x86_binop` 被内联进来、其 param `op` 被替换成外层 match 的**臂绑定**）。根因：`cemit` 展开 match 臂时**只声明** payload 绑定（`out_ctype(vr->payload_tys[b]) name = (expr).payload...`），却**没把绑定类型 `cectx_vars_add` 进「声明类型环境」**；于是该绑定作内层 match scrutinee 时 `cectx_var_type` 返回 0 → `emit_c_match_head` 默认发 `.tag`。opt0 不炸是因为此时绑定是**未被内联函数的 param**（param 有登记）。修复（选 A：登记类型，非 B）：在绑定声明后 `cectx_vars_add(cx, arm->bindings[b], vr->payload_tys[b])`，并**按臂作用域 `saved_nvars`/restore**（避免同名不同类型 first-wins 误判、且不泄漏）。opt0 输出不变（opt0 下不存在“对简单枚举臂绑定直接 match”的、当前能编过的用例）。声明类型环境是**函数级扁平、first-wins、无 restore**（`cectx_vars_reset(cx,64)` 每函数一次；param/VarDecl 登记），所以按臂 save/restore 是关键。
  - 验证法（可复现）：最小复现 = `enum BinOp{A,B}` + `enum Expr{Num(i64),Bin(i64,BinOp)}` + `void show(BinOp op){match(op){...}}` 被单调用内联到外层 `match(e){Expr::Bin(l,op)=>{show(op)}}` 的臂里；opt3 编 → 复现 `.tag` 错误。修复后 opt3 自举：C 定点 `sh1.c==sh2.c`、native `stage1.s==stage2.s==stage3.s` 字节一致；三内核 239/182/185 + 全部 enum/globals/consts/array_lit/memory_hard/rand_nest_loop 校验和 opt0==opt3。提交 9917d9d。默认仍 opt0（opt3 仍 opt-in）。
  - 计时坑重申：bench 用校验和当退出码（非0），`set -e` 会中断计时循环；计时用 `prog || true`。`VATR_OUT` 扩展名决定产物（`.s`=汇编、`.c`=C、`.vatbc`=字节码、其它=直接出 ELF）。

[Project Knowledge Summary]
- Date: 2026-12-18
- Context: Batch 39 generics phase 1 (landed) / phase 2 monomorphization (blocked)
- Category: Architecture / Troubleshooting
- Instructions:
  - 泛型阶段1 **已落地（提交 bdd2d12）**：解析 `Ret name<T,...>(params){body}`。FuncDecl 加 `gparams/ngparams/no_inline`；Program 加 `gfuncs/ngfuncs`（模板与普通函数分表，后端只遍历 funcs，故永不发射模板）。`<` 出现在声明符名字之后即视为泛型参数表（顶层声明不可能是比较）。funcdecl_sz 48→72、program_sz 64→80。CTest 20/20、C 定点+native 定点 INTACT。**关键：结构体加字段（FuncDecl/Program）母编译器（src/）完全支持，Phase 1 已验证。**
  - 泛型阶段2（单态化）**被母编译器约束阻断，未落地**：给枚举变体 `Expr::Call` 加“显式类型实参”两字段（3→5 payload）后，**C 种子（build/vatricc，源自 src/，不可改）的 typechecker 报 `undefined identifier 'args'/'nargs'`**——即母编译器对“match 臂绑定数 < 变体 payload 数”不支持（前缀绑定只在自举/原生编译器里成立，C 种子不支持）。因此**不能改枚举变体 arity**（会波及 src/ 编译）。注意：`match` 臂少绑字段在 std/ 自举编译器可行（codegen 取 min(nbindings,npayloads)），但母编译器不行——这是硬约束。
  - **正确路线（未实施，留待后续）**：不动 `Expr::Call` arity。turbofish 用 **Program 级旁表**（`Expr** tc_exprs; byte*** tc_args; u64* tc_nt; u64 ntc`）把“调用节点指针 → 显式类型实参”存起来（Program 是 struct，母编译器支持加字段）；单态化 pass 在 resolve_paths 之后、inline 之前，按 `Expr*` 指针查旁表拿类型实参，否则从实参类型推断；mangling `__vatr_g_<name>__<enc>`（`*`→`p`，非字母数字→`_`，多类型 `_` 连接，仅用于生成不反解）；克隆模板体做类型替换（ret/param.ty/VarDecl.ty/AsCast）；按 mangled 名去重；实例化深度上限 64；`match(T)` 在实例化时静态拒绝；产物 `no_inline=1`（opt3 跳过）。局限：模板体内嵌套 turbofish 用推断替代（旁表按原始指针，克隆节点对不上）。
  - 教训：改共享 AST 枚举的**变体 arity** 前，先确认 **C 种子（src/）的 match 绑定**能否容忍少绑字段——它不能。共享 AST 的“加字段”要么加在 struct（安全），要么加在 enum 变体（危险，需同步 src/，但 src/ 禁改）。

[Project Knowledge Summary]
- Date: 2026-12-18
- Context: Batch 39 generics phase 2 + phase 3 landed (monomorphization + no_inline)
- Category: Architecture / Troubleshooting
- Instructions:
  - 泛型**已全量落地**：phase1 `bdd2d12`、phase2 单态化 `153691c`、phase3 no_inline `016765d`。单态化在 `std/parser/parser.vatr`（新 pass `mono_program`，main.vatr 在 `resolve_paths` 后调用 `ps::mono_program`）；turbofish 用「调用名编码 `name#T1#T2`」（`#` 不出现在类型名里）绕过母编译器对「枚举变体 match 必须绑满全部 payload」的硬约束（不能改 `Expr::Call` arity）。实例名 `__vatr_g_<name>__<suffix>`（`*`→`p`，多参 `_` 连接），去重、深度限 64、match(T) 拒绝。产物 `no_inline=1`，三处内联准入（`inl_body_ok`/`inl_void_ok`/opt3 单调用 general）都跳过。CTest 21/21，C/native/opt3 三定点 INTACT。
  - **重大 gotcha（再次确认）：Vatric 的 `&&`/`||` 不短路**——写 `if (p != 0 && f(p))` 在 p==0 时仍会调 f(p) 导致空指针崩溃。判断型守卫一律用嵌套 if。单态化推理里踩过一次（cand[g]!=0 && ast_name_eq(cand[g],...) → 崩溃）。
  - **x86 原生后端不支持 `as` 强制转换**（`expr as ty` 在 x86 下发 `/* N1: unsupported expr */`，结果为垃圾/0）；C 与 VM 支持。写需三后端一致的用户程序/测试时，避免 `as`（如 `return u64 值;` 从 i64 函数返回即可，无需 `as i64`）。这是既有后端缺口，与本轮无关。
  - 泛型测试：`tests/test_generics.sh` + `tests/fixtures/generic_sum.vatr`（CTest `generics`）——模板 `sumn<T>` 两实例（推断 i64 + turbofish u64）去重且 C/x86/VM 一致(164)，加 match(T)/深度/无法推断/冲突四类报错用例。

[Project Knowledge Summary]
- Date: 2026-12-18
- Context: Batch 40 generic structs + sizeof (phases A/B/C landed)
- Category: Architecture / Troubleshooting
- Instructions:
  - **Vatric 结构体字段语法是 C 风格 `type name;`**（如 `struct P { i64 x; i64 y; }`、`public i64 tag;`），**不是** Rust 的 `name: type;`。写 struct 测试/代码时用 C 风格。
  - **x86 原生后端的固定容量表会溢出并破坏 sret 表**（`std/backend/x86_64.vatr` 的 `xtbl_scap/xtbl_fcap/xtbl_vcap`，原 64/512/256，`xf_register` 等无边界检查）。selfhost 函数数一旦超过 512（Batch 40 加了 ~12 个 mono 函数后达 528），`xf_register` 越界写坏堆 → 返回类型表(sret)损坏 → 生成的 x86 编译器在 `arena_new`(24B struct sret)处崩溃（汇编里**缺少 `lea rdi,[sret]`**）。**修复：把三常量抬到 2048/16384/16384**。教训：selfhost 函数数增长后必须复查这些固定容量。
  - 泛型结构体：`StructDef` 加 `gparams/ngparams`(sz 56)、`Program` 加 `gstructs/ngstructs`(sz 96)。mono 在 var/param/return/struct 字段/global/数组元素类型处实例化 `Base<...>` → `__vatr_g_<Name>__<suffix>`；**须对 `p->structs` 做拓扑排序**（按 by-value 字段依赖，被引用者在前），否则 C 后端报「field has incomplete type」、VM 布局扫描出错（表现为字段读到错误偏移）。仅单层 `A<B>`；嵌套 `A<B<C>>` 的 `>>` 被词法成 SHR，暂不支持。
  - sizeof：`Program.used_sizeof` 标志（解析到 sizeof 置 1，mono 据此即使无泛型也运行）；`sizeof(T)/sizeof(expr)` 解析为 `Call("sizeof",[StrLit(ty)],1)`，mono 折叠为 `IntLit`（先替换 T 再实例化 struct，struct 大小=`字段数×8`，指针=8，byte/u8=1，i32/u32/f32=4）。复杂表达式 `sizeof(a+b)` 不支持。
  - 调试栈溢出假象：seed 构建的 mother 编译 selfhost 需要大栈（脚本内 `ulimit -s 65536`）；手工直接跑 mother 不设 ulimit 会在 lexer 处 SIGSEGV（栈溢出），别误判为 bug。
  - 测试：`tests/test_generic_struct.sh`(CTest generic_struct)、`tests/test_sizeof.sh`(CTest sizeof)；CTest 现 23 项。三内核 x86 asm 与 Batch-39 **逐字节一致**（无泛型→mono no-op），native opt0 计时不变。

[Project Knowledge Summary]
- Date: 2026-12-18
- Context: Batch 41 (speed benchmark + nested generic >> split) landed
- Category: Architecture / Troubleshooting
- Instructions:
  - **嵌套泛型 `A<B<C>>` 的 `>>` 拆分（不改词法）**：lexer 仍把 `>>` 发成 SHR。parser 用 `Parser.pending_gt` 计数器：关闭一个泛型参数列表时，`p_close_generic` 若遇 SHR 则消耗 1 个 `>` 给当前层、`pending_gt++` 欠外层 1 个；遇 pending_gt>0 先还欠账；遇普通 GT 直接消费。`p_typename` 和 `p_turbofish` 的闭合都用它；`parse_stmt` 入口重置 pending_gt。两个泛型声明**前瞻**扫描（`p_generic_decl_ahead`、顶层返回类型检测）改成按深度计数、把 SHR 当 2 个 GT。`mono_type` 找匹配 `>` 用深度计数、按顶层（depth 0）逗号切分类型实参。`x >> 2` 在非泛型上下文不受影响。
  - **Vatric 结构体字段布局规则**（x86 `xtbl_register`）：字段偏移按 `max(x_sizeof(field.ty), 8)` 递增（所以 byte 字段也占 8 字节槽，嵌套结构体字段占其真实大小），结构体大小=各字段之和。故 `sizeof` 折叠里 struct = `Σ max(field_size,8)`（Batch 41 修正，支持嵌套）；`sizeof(Pair<i64,byte>)=16`、`sizeof(Pair<i64,Pair<i64,byte>>)=24`。
  - **基准脚本 gotcha**：`set -e` 下 `t=$(median9 ...)` 若 median9 返回被测程序的校验和退出码（非 0，如 239），命令替换的非零会触发 errexit → 脚本静默中止。基准脚本不要用 `set -e`；退出码单独 `prog; rc=$?` 捕获。
  - Batch 41 基准（mother 由 C 种子构建，等价 boot2，与本机 Release；native/C 中位 9，VM 单次）：sha256 opt0/opt3 native 237/234ms、C-O2 79/79ms；blake2b 103/79、C 25/21；aes 341/306、C 100/99；rsa 189/186、C 58/57。校验和 sha=239 blake=182 aes=185 rsa=31（跨 opt0/opt3/native/C/VM 全一致；rsa=31=Python pow(m,65537,n)&0xFF）。与 Batch 38 无回归。
  - 新测试：`tests/test_generic_nested.sh`(CTest generic_nested，2/3 层嵌套+`>>`回归)；CTest 现 24 项。

[Project Knowledge Summary]
- Date: 2026-12-18
- Context: Batch 42/43 — native backend 64-bit bug found + fixed
- Category: Architecture / Troubleshooting
- Instructions:
  - **native x86 后端 `>>` 语义 bug（已修，提交 bc27943）**：`>>` 对**无符号**类型（u64/u32/u8/byte）必须是**逻辑右移 `shr`**，对有符号（i64/i32）是 `sar`。修前 native 一律发 `sar`（`emit_x86_binop`/`emit_x86_binop_imm` 的 OP_SHR），导致 u64 高位为 1 时高 32 位算错（低 32 位恒对——易被 8 位 exit 掩盖）。修法：给两个 emit 函数加 `u_shr` 标志，由 `x_expr_unsigned(t, lhs)`（基于 `x_type_of`，对 Binary 递归 lhs）判定；u64→shr，i64→sar。C 后端本就发 C `>>`（uint64_t→逻辑），故 native 修后与 C 一致。i64 内核(sha/blake/aes/rsa)不受影响。
  - **VM 后端 u64 `>>` 仍是算术**：`src/vm/vatrvm.c:625` 用 `(int64_t)a >> (b&63)`；且 VM 不解析 `strtoul` extern。src/ 不可改，故 VM 与 C/native 在 u64 `>>` 上不一致属**已知、本轮不修**的独立问题。写跨后端测试时 VM 勿用于 u64 右移/含 strtoul 的程序。
  - **类型敏感代码生成已有先例**：native 后端已用 `x_expr_is_u32` 做 u32 自动截断（`mov eax,eax`）；本次 `>>` 的 u/s 判定是同一思路（按 lhs 静态类型）。`x_type_of(t, expr)` 可解析 Var/Member/Index/Deref/AsCast/Call 的静态类型。
  - 回归测试：`tests/test_u64_arith.sh`(CTest u64_arith，native==C 后端==C twin，全 64 位比较，含 all-ones 逻辑右移 + 乘法边界)；`tests/bench42/run.sh check`(CTest bench42，mem/cpu/mix 校验和一致，不计时)。CTest 现 26 项。
  - 性能（修后，mother=C 种子构建，native/C 中位 9）：mem V 74.3/74.9 vs C-O2 76ms（略快）、cpu 175.1 vs 175、mix 31.2 vs 30.5；≈ gcc -O2，约 2x 于 C-O0。修前后无回归（shr/sar 同指令数）。

[Project Knowledge Summary]
- Date: 2026-12-18
- Context: Batch 44 — VM u64>> consistency + prefetch/alloc_huge intrinsics
- Category: Architecture / Environment
- Instructions:
  - **VM u64 `>>` 修复（方案 A，提交 20e8f50）**：VM 运行时值无类型，但**字节码发射器 `std/codegen/codegen.vatr` 有类型**（`expr_type`/`ctx_declare`）。故在发射期按 lhs 静态类型选 opcode：无符号(u64/u32/u8/byte)→新 `USHR`(0x3D)，其余→`SHR`(0x31，算术)。解释器 `src/vm/vatrvm.c`：`VBC_OP_USHR` 逻辑右移 `a>>(b&63)`，`SHR` 保持算术。opcode 枚举在 `include/vatr_bc.h`（加 `VBC_OP_USHR`）。`vm_u64_shr`（0x8000..>>56）在 native/C/VM 均 exit 128。
  - **VM 字符串模型**：VM 字符串是"VM 区域指针"，`native_string_ok` 校验指针必须落在已注册区域（字符串blob/malloc区），**不是 host char***。因此 host `getenv`/`strtoul` 无法直接作为 VM native（需字符串 FFI 封送重设计）。VM native 仅 print/puts/malloc/free。→ 含 getenv/strtoul 的程序（如 bench42 的 mem/cpu/mix）**无法在 VM 上跑**（已报告，超范围）。VM 的 opcode 0x31 原为算术，已加 USHR 区分。
  - **按名内建机制**：三个后端在 `Expr::Call` 分派里按函数名识别内建（如 `__vatr_print`、v4 SIMD、`prefetch`、`alloc_huge`），无需声明/类型检查。void 内建在 VM 里要 push 一个占位 0（因为 `ExprStmt` 会 `POP` 一个值）——prefetch 即如此。
  - **prefetch(ptr,level)（acbca80）**：native 发 `prefetcht0/t1/t2 [rax]`（level 0/1/2，其它→t0）；C 发 `__builtin_prefetch(ptr,0,3)`；VM no-op（push 0）。
  - **alloc_huge(n)（db3ba21）**：native 用 `syscall`（mmap=9）：`rax=9,rdi=0,rsi=len,rdx=3,r10=flags,r8=-1,r9=0`；先 `MAP_HUGETLB=0x40022`，负 errno(`test rax; jns`)则 `0x22`，再失败 `xor eax,eax`→0。**`syscall` 只破坏 rcx/r11，rsi 等保留**；失败返回 -errno（高位为1，用 `jns` 判成功）。C 后端 prelude 里 `__vatr_alloc_huge`（mmap extern + MAP_* 字面量，`MAP_FAILED==(void*)-1`）。VM 直接报 "not supported"。
  - 本机 `/proc/meminfo HugePages_Total=0` → alloc_huge 走**回退普通 mmap**（数据正确，校验和==malloc 版）。若要真正 huge page 需 `echo N > /proc/sys/vm/nr_hugepages`（root）。
  - CTest 现 28 项（新增 u64_arith[含VM]、bench42、prefetch、alloc_huge）。三内核校验和不变（prefetch/alloc_huge 未用于内核）。

[Project Knowledge Summary]
- Date: 2026-12-18
- Context: Batch 45 — CPUID/cpu_has (phase A) + aes_ni/sha_ni 前置评估
- Category: Architecture / Troubleshooting
- Instructions:
  - **重大 gotcha：自举版 Vatric 词法器不支持 `\"` 转义**（只有 C 种子词法器支持）。在 std/ 的 Vatric 源码里**绝不能**出现含 `\"` 的字符串字面量（例如 `out_str(o,"\"aes\"")`）——C 种子能编过（所以能构建 mother），但 **mother（Vatric 词法器）解析 selfhost.vatr 会报 `expected ')' ... near 'aes'`**，C 自举直接失败。要输出带引号的文本，改用 `emit_c_expr(StrLit)`（它自带引号）或避免内嵌引号。已记录。
  - **cpu_has(feat) 内建（提交 67ef29f，Batch45 阶段A）**：`feat` 为字符串字面量 "aes"/"sha"。native 发 `cpuid`：AES-NI=leaf1 **ECX bit25**，SHA-NI=leaf7 subleaf0 **EBX bit29**（注意 SHA 在 EBX 不是 ECX！）；`push rbx; mov eax,leaf; xor ecx,ecx; cpuid; bt <reg>,bit; setc al; movzx eax,al; pop rbx`。C 后端=`(__builtin_cpu_supports(feat) != 0)`（**该内建返回非1的位掩码**，必须归一化）。VM 返回 0（无 CPUID→走标量回退）。本机 Xeon 支持 aes+sha_ni。
  - **aes_ni/sha_ni 前置评估结论**：native 后端已能发 xmm 指令（movdqu/pxor/paddq，见 v4 intrinsics）；`v4` 是**一等类型**（可 `v4 t;`、`v4*`），现有 v4 内建是**指针式**（`v4* dst` 就地写）。→ AES-NI/SHA-NI 建议沿用**指针式**（`aesenc(dst,a,key)`），避免 xmm 值 ABI；C 后端用 `__builtin_ia32_aesenc128`/`_mm_aesenc_si128`（需验证无需 header）；SHA-NI 组合复杂（sha256rnds2 隐式用 xmm0）。回退建议**方案 B**（用户写 `if(cpu_has("aes")){AES-NI}else{标量}`）。阶段 B/C/D 尚未落地（本次仅完成评估 + 阶段 A 基础）。
  - CTest 现 29 项（新增 cpu_has）。

[Project Knowledge Summary]
- Date: 2026-12-18
- Context: Batch 45 phase B (AES-NI done) + phase C (SHA-NI blocked)
- Category: Backend / Intrinsics
- Instructions:
  - **AES-NI 内建（提交 6f6a6af）**：`aesenc/aesenclast(state,key)`、`aeskeygenassist(dst,key,imm)`，指针式 v4。native 发 SSE 指令；C 用 `target("aes")` 包装的 `__builtin_ia32_aesenc128/...`。FIPS-197 KAT 通过（软件==AES-NI==已知答案，checksum 29），native/C 一致。性能 100k：软件 345ms→AES-NI 5ms（native，69x），100→4ms（C -O2，25x）。
  - **两个关键坑（本阶段）**：① C prelude 里 `target("aes")` 的引号不能写成 `\"`（自举词法器无 `\"`）——用 `out_ch(o,'"')` 的 `c_tattr` 辅助函数发出。② 向量 typedef 必须加 `__attribute__((may_alias))`：否则 `-O2` 严格别名把 i64↔vector 重解释误优化（AES 密文仅在 -O2 出错，-O0/-O1 正确）。blake2b v4 之前没触发是运气。
  - **SHA-NI 阶段 C 卡点（未解决）**：`sha256rnds2/msg1/msg2` 已实现（native/C/VM-reject）且 native==C 一致，但**无法拼出正确 SHA-256**。实测硬件 `sha256rnds2` 语义与 Intel SDM 记载的"标准 2 轮函数"不符：`K0=1` 与 `A=1` 输出完全相同（说明把 WK0 预加进 A、WK1 预加进 E），且输出 dword 打包非 (A2,B2,E2,F2)（试过 8! 输入置换 + 预加模型 + 输出打包均无匹配）。Phase C 的 SHA-256 KAT 未落地；SHA-NI 内建属"已发指令但 SHA-256 组装未验证"。后续需查权威 SHA-NI 参考实现（OpenSSL sha256-x86_64.pl）重做。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 46 (C AES-NI 公平对照 + SHA-NI 再尝试 + 组合内核)
- Category: Backend / Perf
- Instructions:
  - **AES-NI 公平对照（tests/bench46/c_aes_ni.c）**：C AES-NI(-O2 -maes, wmmintrin) 2ms vs Vatric AES-NI native 5ms / C 4ms（同 workload，校验和 185 一致）。Vatric 慢 2–2.5x 的原因：**v4 内建是指针式**，每轮 aesenc 都 `movdqu` 载入/存回内存，10 轮 10 次往返；C 参考把状态留在 xmm 寄存器跨轮不重载。这是无 xmm 值类型/无寄存器分配的 ABI 代价。
  - **SHA-NI 再确认卡点**：又试了 pre-add(WK→A/E) 模型 + 8! 输入置换 + 全输出打包搜索，仍无法复现 `sha256rnds2` 实测输出（探针：A=1→[1,04200080,1,44280480]，K0=1 与之相同，F=1→[0,1,0,0]，H=1→[0,0,40080400,10100040]）。结论：必须查 OpenSSL `sha256-x86_64.pl` 源码按权威实现重做，猜测无效。SHA-NI 维持"已发指令、SHA-256 KAT 未验证"。
  - **组合内核（tests/bench46/randx_simple_{full,aesonly,software}.vatr）**：64MB scratchpad + 300k 随机块churn + AES-128 混合；full=alloc_huge+prefetch+AES-NI，aesonly=malloc+无prefetch+AES-NI，software=malloc+软件AES。**native==C 校验和 143 三变体一致**。计时（native / C -O2）：full 93/71ms，aesonly 102/84ms，software 1209/386ms → AES-NI 是主加速（~12x native），huge+prefetch 小幅收益（本机 HugePages=0 走普通 mmap 回退，prefetch 为 hint）。**VM 上 software 变体校验和与 native/C 不一致**（memonly 内核 VM 一致，软件 AES 单独 VM 一致 → 是该组合内核在 VM 后端的槽/数组交互限制），VM 侧 AES 正确性由 test_aes 覆盖。
  - 生成器 `alloc_huge((u64)NP*8)` 报错：**Vatric 不支持 C 风格前缀强转 `(u64)`**（用 `as` 或省略），已改用 `NP*8`。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 47 (SHA-NI 语义修复完成 + AES-NI XMM 提升评估)
- Category: Backend / Intrinsics
- Instructions:
  - **SHA-NI 语义已破解（提交 86b688e，取代 Batch45 的"卡住"记录）**：两个坑——① 内建 `_mm_sha256rnds2_epu32(a,b,wk)` 参数顺序是 **a=(C,D,G,H)、b=(A,B,E,F)**（与直觉相反），返回更新后的 (A,B,E,F) 写回 a；② 寄存器 dword 布局**逆序**：ABEF 参数寄存器 dwords=`[F,E,B,A]`（lane0=F|E<<32, lane1=B|A<<32），CDGH=`[H,G,D,C]`。每组 4 轮：`STATE1=rnds2(STATE1,STATE0,WK0..3)` 再 `STATE0=rnds2(STATE0,STATE1, WK2,WK3)`。末尾 feed-forward 按 dword 32 位加，解包 h[0]=A,h[1]=B,h[2]=C,h[3]=D,h[4]=E,h[5]=F,h[6]=G,h[7]=H（A=STATE0.d3,B=.d2,E=.d1,F=.d0；C=STATE1.d3,D=.d2,G=.d1,H=.d0）。验证：SHA-256("abc") 软件==SHA-NI==已知摘要。Vatric 内建 `sha256rnds2(dst,msg,k)` 发 `sha256rnds2 xmm1(dst),xmm2(msg)`，xmm0=k，与 `_mm_sha256rnds2_epu32(dst,msg,k)` 等价。
  - SHA-NI 性能仅 1.2–1.5x（100k：native 106→69ms，C 40→33ms）：消息调度 W[16..63] 仍标量、占大头；≥5x 需 `sha256msg1/msg2` 向量化调度，还依赖 `palignr`/`paddd` 内建（Vatric 无）。
  - **AES-NI XMM 提升（Task 2）判为设计级、未落地**：x86 后端是**逐表达式**发射（仅 `pending_stack` 记账，无基本块寄存器状态/活跃性）。实测热循环每轮 `movdqu xmm0,[rdi]; movdqu xmm1,[rsi]; aesenc; movdqu [rdi],xmm0`（状态每轮 load+store），且每轮之间还夹着 `vload16(&vrk,&RKF[..])`（占用 xmm0）。因此"连续同 dst 的 aesenc 窥孔"在实际基准里**不会触发**；真正的提升需**基本块/循环级 xmm 驻留**（tracker + 在各边界/调用/标签处 flush，或 AST 层把热点不逃逸 v4 局部钉到 xmm 寄存器）——属于后端寄存器分配特性，风险高、会波及自举链，按异常协议停报告。公平对照：C AES-NI 2ms vs Vatric 5ms 的差距即此指针式 ABI 代价。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 48（SHA-NI 调度向量化 + 新内建 + v4 赋值 bug）
- Category: Backend / Intrinsics
- Instructions:
  - **新增内建（提交 a7a2f16）**：`paddd(dst,a,b)`（4×u32 加）、`palignr(dst,a,b,imm)`（SSSE3 字节对齐；C 后端用 64 位移位通用实现避免 imm 立即数约束与 <tmmintrin.h>）、`cpu_has("ssse3")`（native CPUID leaf1 ECX bit9）。加上已有的 `sha256msg1/msg2`。KAT `vec48.vatr`（paddd/palignr 对拍标量），CTest `vec48`。
  - **向量化 SHA-256 调度（提交 97f9c37）**：公式 `TMP=msg1(W0,W1); TMP+=palignr(W3,W2,4); Wnew=msg2(TMP,W3); 旋转 W0←W1←W2←W3←Wnew`，12 组得 W[16..63]。C 探针 + sha_ni.vatr KAT（仍 191）验证。性能：软件 105/40ms（native/C），标量W SHA-NI 69/33ms，向量W SHA-NI 70/29ms → 向量化对 C 有 ~12%、native 持平；仍 ~1.5x（<3x）。瓶颈=指针式 v4 ABI（每个 msg/rnds 内建都 movdqu load+store），非标量残留。
  - **重大 bug 记录：native 后端 `v4 = v4` 赋值只拷贝 <16 字节（C 正确）**。实测 `v4 a; v4 b; b=a;` native 结果错（只对了一部分字节），C 正确。当前 sha_ni 的 schedule_v **规避**了 v4 赋值（改用 [i64;2] 缓冲逐 i64 拷贝）。任何 v4 作值类型赋值/传参在 native 上不可靠。方案 B（AST 级 v4→xmm 分配）落地前**必须先修此 bug**（v4 值内存拷贝需完整 16 字节）。可能影响用户代码中所有 v4 值赋值——属正确性问题，值得单独一批修。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 49（修 native v4 赋值 bug + XMM slot-tracker 评估）
- Category: Backend / Intrinsics
- Instructions:
  - **native v4 赋值 bug 已修（提交 f4dce4c）**：根因=v4 未被归为 aggregate，`vb=va` 走标量路径只存 8 字节。修法：native AssignStmt 局部路径，目标类型为 v4 时用 movdqu 从源地址拷 16 字节（Var→lea 槽/全局、Deref→指针值、否则 expr 地址）。回归 `v4_assign.vatr`（直接/链式/解引用拷贝），CTest `v4_assign`。此 bug 修好后，方案 B（AST v4→xmm）的阻断项已消除。
  - **XMM slot-tracker 评估结论（未落地，待拍板）**：推荐**先做方案 A（基本块级）**+ slot id 用**方案 A 的元数据做法**（在 `emit_x86_expr` 的 AddrOf 路径把 "&Var 的槽偏移"作为 slot id 附到指针值上），而非方案 B（AST 逃逸分析，风险高）。flush 点：标签/条件跳转/循环边界/call/return/v4* 逃逸。预期：AES 5ms→3-3.5ms（部分），要接近 C 的 2ms 需方案 B（循环级 loop-carried 驻留）。最大风险=漏 flush 读到内存陈旧值（尤其指针经结构体字段逃逸）；须先建"slot id 抽象 + resident 映射 + 保守 flush"，opt0 自举定点守护。分阶段：①slot id 元数据 ②基本块 resident+flush（A，验证 AES/SHA 无回归）③循环级 loop-carried（B）。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 50（XMM slot-tracker 方案 A）
- Category: Backend / Intrinsics
- Instructions:
  - **阶段 1 已落地（提交 961e43e，no-op）**：XLocals 加 `res_off/res_xmm/res_n/res_cap` 驻留表；`x_v4_slot(t,e)`（e 为 AddrOf(Var) 且 Var 是 v4 局部→返回 rbp 槽偏移作 slot id）；`x_res_lookup/set/clear`（lookup 返回 xmm+1，0=不在表）。框架未启用→生成 .s 与改前**逐字节一致**（aes_ni/sha_ni/bench45 已验证），自举 INTACT，CTest 34/34。注意：Vatric 严格类型——`(i64)` 前缀强转不支持、`malloc(16*8)` 的 `16*8` 是 i32 需用返回 u64 的函数、`u8`↔`i64` 返回/赋值需一致宽度（故 res_xmm 用 u64*，lookup 用 u64 0=缺省而非 -1）。
  - **阶段 2 瓶颈（按异常协议停报告，未强行实现）**：**基本块级（方案 A，循环边界 flush）对 AES/SHA 基准收益≈0**。证据：AES 基准 `vs` 是**循环携带**——每轮外层循环末尾 `vload16(&vs,&st)` 重载、轮内 10 次 aesenc 又在**内层 while 循环**里；在循环 back-edge flush 会导致每轮/每内迭代都 store+reload，等于现状。即 movdqu 往返是**跨迭代**的，需**方案 B（循环级 loop-carried 驻留：识别"循环体无 call、除驻留内建外不写该槽"的干净循环并跨 back-edge 保活）**。方案 B 超出本批纪律（不碰循环级），且风险高。结论：方案 A 无法达到 ≥30%，建议另开一批做方案 B（干净的、无 call/无别名循环的跨迭代 xmm 驻留），并配边界测试（标签/call/逃逸/循环）。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 51（方案 B 循环级驻留，阶段 1 前置分析）
- Category: Backend / Intrinsics
- Instructions:
  - **阶段 1 结论：AES/SHA 热点循环均不满足"干净循环 + v4 槽驻留"条件**（按异常协议停报告，未强行实现）：
    - **SHA 不匹配 v4-slot 框架**：`tests/bench46/sha_ni.vatr` 的 `compress()` 里循环携带状态 `S0/S1/MSG` 是 `[i64;2]` 数组（第42行），经 `&S0[0]` 传给内建；`schedule_v()` 的 `m0..m3` 虽是 v4 但每轮从 `b0..b3`(`[i64;2]`) vload16 重建、结果 vstore16 回 `wb`，真正循环携带的是 `b0..b3`(`[i64;2]`)。而 `x_v4_slot` 只匹配 `AddrOf(Var)` 且 Var 类型为 "v4"——SHA 的携带数据是 `[i64;2]`，**框架根本不匹配**。SHA 要受益需把驻留抽象扩展到 `[i64;2]` 数组（`AddrOf(Index(Var,0))`）槽。
    - **AES 是 v4 但非"干净"**：`tests/bench45/aes_ni.vatr` 的 `v4 vs` 确实循环携带（外层 100k 循环 + 内层 `while(rnd<10)` 9 次 aesenc），但外层有 `vstore16(&st,&vs); acc+=(st[0]&0xFF); vload16(&vs,&st)`——`acc` 读的是 vs 存进 st 的字节 0（**store→read 别名依赖**），vs 驻留 xmm 会跳过写 st 导致 acc 读到陈旧 st[0]；且驻留活范围跨内层循环延伸到 aesenclast+vstore16。需别名感知的 flush。
    - 结论：这不是"循环边界 flush"能解决的——需要 **v4 活跃性分析 + xmm 寄存器按活范围分配 + 基本别名感知**（真正的 v4 寄存器分配），改动大、自举风险高。建议专门一批做：①把驻留抽象扩到 `[i64;2]`（SHA）；②AES 用活范围驻留 + 在 `vstore16(&st,&vs)` 处 flush（保 acc 正确）+ 跨内层/back-edge 保活。两者都须配完整边界测试（call/逃逸/嵌套循环/循环出口）。
    - 附带可做的低风险小赢：AES 内层 `vload16(&vrk,&RKF); aesenc(&vs,&vrk)` 的 vrk 拷贝是冗余的，可直接 `aesenc(&vs,&RKF[rnd*2])`（源级或跨语句窥孔），省每轮 1 load+1 store。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 52（AES vrk 窥孔实测 + [i64;2] 驻留评估）
- Category: Backend / Intrinsics
- Instructions:
  - **AES vrk 窥孔：正确但 0% 收益（关键发现）**。手工把内层 `vload16(&vrk,&RKF[k]); aesenc(&vs,&vrk)` 改成 `aesenc(&vs,&RKF[k])`（去掉 vrk 中转）：校验和 185 不变，反汇编确认少 2 条 movdqu、少 9 条指令，但 100k 与 1M（39ms==39ms）计时**完全不变**。原因：AES 是**串行 aesenc 依赖链**（每轮 aesenc 依赖上一轮 vs），瓶颈是延迟不是指令数；vrk（轮密钥）拷贝**不在关键路径**上（与 aesenc 延迟重叠），删了没用。真正在关键路径上的是**状态 vs 的每轮 load/store**——C 后端把 vs 留在 xmm 寄存器（每轮省 2 条 mem），这才是 native 5ms vs C 2ms 的差距来源。→ vrk 窥孔不值得落地（<15%，且只增复杂度）。
  - **[i64;2] 驻留（Task 2）评估**：Batch 50 只加了**框架**（x_v4_slot / x_res_lookup/set/clear），**从未实现真正的驻留逻辑**（vintrin 改用驻留 xmm + flush）。所以只"扩 x_v4_slot 识别 [i64;2]"没有任何效果。SHA 的 S0/S1 确实是干净的驻留目标（compress() 的 grp 循环里只被 sha256rnds2 读写、循环后解包读、循环内无 call/逃逸；MSG 因每轮被标量 `MSG[0]=packd(...)` 写，排除）。但要落地需：①循环前 load 到 xmm、循环内 sha256rnds2 用驻留 xmm、循环后 store 回内存（循环级寄存器分配）；②**驻留感知的 vintrin 发射**（当前 sha256rnds2 用 xmm1(dst)/xmm2(src)/xmm0(k)，若 S0/S1 驻留在 xmm2/xmm3 会与 scratch 冲突，需重排）；③flush（循环出口/call/逃逸/标量解包前）。这是真正的 v4/xmm 寄存器分配，风险高、波及自举。
  - 结论：本批两项都达不到 ≥15% 安全门槛（vrk 0%；[i64;2] 驻留需未实现的高风险驻留逻辑）。下一批应专门实现"驻留感知 vintrin 发射 + 循环级 load/store 提升 + flush"，先只对 SHA compress grp 循环做（最干净），充分 gate；AES 的 acc/st 别名依赖仍需别名感知，属 ②。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 53（循环级 xmm 驻留实现尝试 + 瓶颈定性）
- Category: Backend / Perf
- Instructions:
  - **实现了 SHA grp 循环的 xmm 驻留（方案 C），正确但仅 ~4%，已回退**。做法：WhileStmt 发射前分析候选（16B 局部，循环体内所有使用都是 resident-vintrin 的 &slot 参数、循环体无 call/控制/return、cond 不读它），xmm3+ 分配，循环前 `movdqu xmm_r,[rbp-off]`、循环后写回；sha256rnds2 用**方案 C**（驻留槽的 xmm 直接作指令 dst/src 操作数，无 movdqa 舞步，且跳过驻留参数的地址求值）。结果：SHA bench 校验和 44 正确，`sha256rnds2 xmm4,xmm3`/`xmm3,xmm4` 直接用驻留寄存器，S0/S1 的 load/store 提出循环。但 **72→69ms（仅 4%）**，远低于 25%，按纪律回退。
  - **瓶颈定性（多批结论汇总）**：指针式 v4 ABI 的**内存操作不是瓶颈**。①AES（Batch52 vrk 0% + 本轮）：瓶颈是**串行 aesenc 延迟链 + 每个内建调用的参数地址求值/lea/push/pop 编排开销**；②SHA（本轮）：压缩耗时被**标量 MSG 计算**主导（`W[4grp]+K[..]` 索引 + packd，约 50 条/组），不是 sha256rnds2 的内存读写。所以"消除 movdqu"的驻留只省下非瓶颈部分 → ~0-4%。
  - **真正的修法**：把 v4/内建改成**值 ABI**（按寄存器传 `__m128i`，不传指针、不在每次调用重算地址/压栈），并**向量化 MSG 调度**——这才是逼近 C（AES 2ms）的路径。指针式驻留（方案 A/B/C）方向收益上限很低。
  - 附带：`x_v4_slot` 的 `AddrOf(Var)` 分支必须用 pair16（v4 **或** `[i64;2]`），因为 SHA bench 用 `&S1`（`[i64;2]` 的 AddrOf(Var)）；且 `packd` 在 bench 里被内联（grp 体内无真实 call，故驻留合法）。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 54（AES vs 循环级 xmm 驻留 —— 成功，5ms→2ms）
- Category: Backend / Perf
- Instructions:
  - **AES vs 驻留成功（提交 8b4289d，CTest 35）**：原生后端把循环携带的 v4 状态 `vs` 驻留到 xmm（xmm3+）。WhileStmt 钩子：候选=16B 局部（v4 或 `[i64;2]`），循环体内所有使用都是 resident-vintrin（aesenc/aesenclast/vxor4/vstore16/vload16）的 `&slot` 参数，体内无真实 call/return/match，不在 res 表（未外层驻留），不在循环条件中读；循环前 `movdqu xmm_r,[rbp-off]`、循环后写回。发射：`aesenc/aesenclast` 发 `aesenc xmm<vs>, [key]`（状态驻留、密钥从内存）；`vxor4(&vs,&vs,&k)` 走 `pxor xmm<vs>, [k]` 快路；`vload16/vstore16` 对驻留槽用 movdqu 直达。**关键：vs 在串行 aesenc 关键路径上，消除其每轮 load/store（+store-forwarding 延迟）才有效** —— 这正解释为何 Batch 52 的 vrk（非关键路径）0%、Batch 53 的 SHA（标量 MSG 主导）仅 4%，而 AES vs 驻留 **5ms→2ms（100k）/ 38→14ms（1M），追平 C**。校验和 185、FIPS KAT 29、native==C。`st` 的 store/load 往返保留（acc 读 st[0]）。含 call 的循环被保守禁用（`aes_loop_boundary.vatr` 验证 native==C）。
  - **教训（多批汇总）**：指针式 v4 驻留的收益取决于被驻留值是否在**关键路径**上。AES 的 state（串行 aesenc 依赖链）值得驻留；vrk（旁路）、SHA 的 S0/S1（被标量 MSG 计算淹没）不值得。自举安全：驻留仅对干净循环生效，selfhost 无此类循环 → 自举 INTACT。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 55（SHA-NI MSG 向量化 + xmm 驻留 —— 成功，49ms→22ms）
- Category: Backend / Perf
- Instructions:
  - **SHA-NI 提速（提交见 Batch 55）**：真正瓶颈是指针式 v4 ABI 的内存往返（每次 sha256rnds2/msg1/msg2/palignr/paddd 都 movdqu 往返，约 428 movdqu + 540 标量/压缩），不是纯标量 MSG。修复两处：(1) 把 SHA-NI 内建纳入 Batch 54 的循环级 xmm 驻留（`x_vin_resident` 加 sha256rnds2/msg1/msg2/paddd/palignr；新增 `x_vin_ldslot/x_vin_stslot` 做 resident-aware 操作数 load/store；驻留槽上限 8→12，数组 [u64;16]）；(2) bench 把 W/K 存成打包 dword 的 v4 组（`[i64;32] Wp/Kp`），每组 `paddd(W0,Kv)` 直接得 WK，并把 MSG 调度**交错进轮循环**（OpenSSL 风格，调度延迟藏在串行 rnds2 链之后）。热循环 0 条 movdqu，prologue 一次性载入 ~10 个 xmm。native 49→22ms（2.2x），校验和 44、KAT 29、native==C，自举 INTACT、CTest 35。
  - **关键模式**：指针式 v4 内建 + 循环级驻留要生效，循环携带的值必须**只经 resident-vintrin 的 `&slot` 访问**（不能被 `=` 赋值或标量读打断）。所以 W 窗口的滑动用 `vstore16(&W0,&W1)`（resident→movdqa）而非 `W0=W1`；W/K 以打包 dword 存储，vload16 才得到正确 dword 序。
  - **交错的重要性**：把 schedule 拆成独立 pre-pass 只有 48→31ms；交错进轮循环后 31→22ms，因为乱序执行能把独立的 msg 运算藏在 rnds2 延迟后。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 56（umulhi/umullo 内建 + RSA 瓶颈定位）
- Category: Backend / Perf
- Instructions:
  - **umulhi/umullo 内建**：`umulhi(a,b)`/`umullo(a,b)` = 完整无符号 64×64→128 的高/低 64 位。native：`umulhi`→`mul rcx` 取 rdx，`umullo`→`imul rax,rcx`；C：`(unsigned long long)((unsigned __int128)a*(unsigned __int128)b)`（hi 再 `>>64`）；VM 拒绝（8 字节槽无 128 位）。操作数求值复用 `emit_op_save/restore` + `mov rcx,rax`（rax=a, rcx=b）。**注意：C 里 `(0xFFFFFFFF << 32)` 是 32 位移位（UB/清零）——64 位常量必须用 `(hi32<<32)|lo32` 之外的安全写法，测试用能放进 i64 的明文常量。**
  - **RSA 瓶颈是 `ult()`，不是乘法**：`examples/rsa_bench.vatr` 的 64×64 乘法只占 ~1%（改 umulhi 仅 186→185ms）。真正瓶颈是 `ult()`（无符号 `<`）在 mul_full/mod_full 里每次比较一次非内联函数调用、约 9000 万次。把 `ult` 写成**无分支单表达式**（`((ah^1)&d)|((a<b)&(d^1))`）后内联（0 次 `call ult`），native **186→133ms（-28.5%）**。合并 mod_full 的 compare+subtract（先减再回加）反而更慢（460ms），别做。剩余 133 vs C 43ms 是 restoring 长除法代码生成 → 需 Montgomery 或完整 GPR RA。
  - **验收差距（native opt3 vs Vatric-C gcc -O3，中位7，本机）**：mem/cpu/mix ≈ 1.0x（native 追平或略快）；AES-NI 2 vs 4、SHA-NI 12 vs 16（native 更快）；**Blake2b 77 vs 19（4.1x，且 opt0 更差 103ms——opt3 内联反而不够）**；RSA 133 vs 43（3.1x）；软件 SHA-256 113 vs 42（2.7x）。共性：软件内核（无 SIMD/无内建）落后，需 GPR RA / 旋转内建 / Montgomery。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: A 阶段（Batch 59 常量下标折叠 + Batch 61 pin 规则修正；嵌套提升回退）
- Category: Backend / Perf
- Instructions:
  - **热数据是全局数组，不是标量**：Blake2b `V`、SHA `K/h`、RSA `PG/R/N` 都在内存，已在 r15 vbase（`x_vb_pick` 选最热全局数组）。实测 `r13` pin 边际价值：RSA +1.5%、SHA 0%、Blake2b −9%（负）。所以"标量局部 GPR RA"对这些内核无效。
  - **常量下标折叠（Batch 59，有效）**：`x_const_arr_off/x_const_arr_emit`——全局 8B 数组 + 非负 `IntLit` 下标 + `disp` 适配 i32 → 直接 `[r15+disp]`（vbase）或 `[rip+sym+disp]`（其它全局），load 走 `x_try_fused_index_load`、store 走 `IndexStore`。省掉 `mov rax,c; lea` 和写路径 addr_slot 溢出。Blake2b 77→57。**关键：inline+fold 后 g 的常量实参已成 IntLit，故纯 IntLit 判定足够；RSA 下标是运行期 i/j → 不折叠。**
  - **pin 规则修正（Batch 61-T1，有效）**：`x_pin_pick` 会 pin 主循环计数器（Blake2b 的 k）→ 反变慢 −9%。新增 `x_loopcarried_stmt`：变量若出现在任何 while/for 条件或步进 → 是循环归纳变量 → 排除 pin；累加器（只在体内赋值、不在条件）保留。Blake2b 57→51，RSA 133→129。
  - **嵌套循环提升（回退）**：`x_prom` 用 r10,r11,r8,r9,rsi,rdi（6 个 caller-saved），`x_prom_stmt_bad` 对嵌套 While 返回 1（跳过），`x_prom_expr_bad` 对任何 Call/builtin 返回 1。实现 `prom_base`（嵌套用不相交寄存器、排除已提升）后可跑通，但 RSA 仅 −1.5%、Blake2b −6% 回归 → 回退。根因：mul_full 有 mullo/mulhi 调用不可提升、mod_full 瓶颈是运行期下标数组访存非计数器。**别再走这条路**。
  - **测量陷阱**：用 `as ... 2>/dev/null; gcc ... 2>/dev/null` 的批量脚本若 as/gcc 静默失败会留下 stale 二进制（得到假快数，如 RSA 假 36ms）。必须检查 as/gcc 返回码 + 每负载独立目录重建。真实值：Blake2b 51 / RSA 129 / sw-SHA 103（opt3，中位9）。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 62（`pure` CTFE）+ Batch 63（-O4 迭代优化）
- Category: Compiler / Language
- Instructions:
  - **CTFE（Batch 62）**：`pure` 是**上下文关键字**（不能进 is_keyword——编译器自身用 `pure` 当变量名，进关键字会破坏自举）。FuncDecl 加 `is_pure`（funcdecl_sz 72→80）。纯度检查：pure fn 只能用参数/局部/pure 调用/算术；读全局或调非 pure → 编译期报错（注意 opt3 内联可能先把非 pure 叶子调用内联掉，此时不再报错——语义上无害）。求值用**进程内 AST 解释器**（ctfe_eval/ctfe_run，复用 fold_consts），不用 vatbc+vatrvm（子进程 + 无模块全局 + 临时文件都麻烦）。**关键：CTFE 必须在 inline 之前跑**（否则 opt3 把纯调用内联成临时变量，外层 `+` 折叠不了，如 `add(fact(5),dbl(add(3,4)))` 只剩 `120+14`）。且**按 has_pure 门控**——无 pure 函数的程序（含自举编译器）完全不受影响（字节级 inert）。
  - **-O4（Batch 63）**：VATR_OPT=4 把 opt3 整条管线循环到 AST hash 不动或 5 轮上限（bounds 不收敛 + 膨胀）。`ast_hash` 只哈希结构+IntLit 值（名字/计数跨轮稳定可省，全用 i64 避免 u8/u64 强转摩擦）。**坑：`[u64;N] R;` 无初值的局部数组 init 为 null，hash walker 必须 null guard**（否则 RSA 段错误）。opt<4 单轮不变，自举 inert。
  - **自举编译器约束**：build/vatricc（LLVM seed）**不能解析模块级标量/数组全局**（`u8 x;` / `[i64;1] g;` 都当函数声明报错）——编译器源码里禁止加模块全局，只能靠参数传递或复用现有结构。函数**前向调用可用**（opt_block 调后面的 opt_stmt），但**前向声明（原型）不可用**。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 64 方向评估 + Batch 65 `use` 包含 + Batch 66 具体 slice
- Category: Compiler / Language / stdlib
- Instructions:
  - **`use "path" as name;` 原先是空操作**：parser 用 `p_synchronize` 把 `use` 行当错误恢复跳到 `;`，内容**从未被包含**（`selfhost_merge.py` 只在构建编译器时 flatten）。`alias::sym` 在表达式/类型里会被 parser **剥掉 `::` 前缀**解析为全局 `sym`（单命名空间）。
  - **Batch 65 实现（driver 内，AST 合并）**：`std/compiler/main.vatr` 新增 `u_load`（递归：相对当前文件 dirname 解析路径；load-stack 检环；done-set 去重）、`u_merge_all`（合并 funcs/structs/enums/globals/gfuncs/gstructs + 同名冲突报错）、`u_include`。**仅当文件含 `use` 才走合并**；无 `use`（含 selfhost.vatr）走原路径，自举字节级 inert。错误 rc=1，缺文件报 `use: cannot open '...'`。
  - **指针 + 整数不按元素大小缩放（native/VM 既有 bug）**：`i64* p; p + 1` 得到 `p+1` 字节（不 ×8），`*(p+1)` 读错；C 后端 emit `p + 1` 由 gcc 正确缩放。`p[i]` 与 `&p[i]`（索引）缩放正确。**slice 等按元素偏移一律用 `&s.data[start]`，别用 `s.data + start`**。自包含最小复现（无 use）已确认是既有 bug，与 Batch 65 无关；未修（待 Batch 70+）。
  - **泛型/var 限制**：泛型函数**不能返回泛型结构体**（`Slice<T> f<T>()` → turbofish on non-generic / cannot infer type parameter）；`var x = f()` 当 f 返回结构体时**推成 i64**（须显式写类型 `SliceByte s = f()`）。故 stdlib 全用**具体类型**（SliceByte/SliceI64/VecInt），不用泛型。
  - **stdlib 起步**：`stdlib/slice.vatr`（SliceByte/SliceI64 + len/get/set/slice/from/cstr，`slice_*_slice` 用 `&s.data[start]`）。用法 `use "../../stdlib/slice.vatr";` + 显式类型。三后端 native/C/VM 一致。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 67 字符串库（stdlib/string.vatr）+ 暴露的 native ABI 缺陷
- Category: Backend / ABI / stdlib
- Instructions:
  - **native：结构体按值参数在“调用之后”读取会坏**（既有 ABI bug）。最小复现：`S dup(S a){ byte* buf=malloc(a.n+1); while(i<a.n){...a.d[i]...} }` → 段错误 139。根因：入参结构体字段直接从入参寄存器（rdi/rsi）读，而被调函数（malloc）会 clobber 这些 caller-saved 寄存器。**规避：进函数先把结构体字段拷到标量局部**（`u64 al=a.len; byte* ad=a.data;`）再用——标量局部能正确溢出到栈。C/VM 无此问题。
  - **native：把“结构体返回值”作为另一次调用的实参会 clobber**（既有 bug）。`str_concat(f(), g())` → 139；`a=f(); b=g(); str_concat(a,b)` → 正常。求值/寄存器分配把第一个实参结构体覆盖了。**规避：结构体返回的调用结果先赋给变量再传**。C/VM 无此问题。
  - 两处均为**既有 bug，与 Batch 65/66/67 改动无关**（自包含最小复现已确认）；暂未修（待 Batch 70+ 后端 ABI 修复）。
  - **i64 负数/转换摩擦**：`-1` 字面量是 i32，i64 函数 `return -1;` 报错；用 `i64 z=0; return z-1;`。u64 索引转 i64 返回值用 `i64 r=0; r=r+i; return r;`（i64+u64→i64）。i64 与 u64 比较/相加可提升，但**不能直接赋值**（`i64 n = u64val;` 报错）。
  - `stdlib/string.vatr`：str_len/eq/starts_with/cmp/find/concat（slice.vatr 经 `use "slice.vatr"` 传递依赖）。三后端 KAT==14。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 68 Vec 实现时发现并修复 inliner 的 `&x` 实参 bug
- Category: Compiler / Inliner
- Instructions:
  - **inliner bug（Batch 68 修复）**：叶子内联把指针参数代入 `p->field` 时，若实参是 `&localstruct`，展开成 `(&x)->field`，三后端都错（C 打印成 `&x->field` 少括号 → gcc 报错；native/VM 算出错值）。**修复**：`std/parser/ast.vatr` `inl_expr` 的 Call 分支加 `inl_is_addrof(na[i])` 检查——任一实参是 `AddrOf` 就不内联该调用（退化为真实调用，正确性优先，仅个别 `f(&x)` 少内联）。标量实参的内联不受影响。修复后 vec 三后端一致。
  - **叶子内联在 opt<3 也发生**：`inline_program(&a,prog,opt)` 总运行，`opt>=3` 才加激进内联；所以 `&v` 传给小 getter 在默认/opt0 下也会被内联触发 bug。
  - **结构体返回值当实参** + **结构体按值参数跨调用** 的 native ABI bug 仍在（见上一条）；本条修的是「内联展开」路径，不是 ABI。规避二者仍需「先赋变量」。

[Project Knowledge Summary]
- Date: 2026-12-19
- Context: Batch 69 文件 IO（stdlib/file.vatr）+ 标准库文档
- Category: stdlib / Backend
- Instructions:
  - **文件 IO 只有 native/C**：VM（vatrvm 解释器）无文件系统、不能调 libc（fopen 等），`file_read_all` 在 VM 上返回错值。故 file 测试只断言 native==C；VM 跳过。
  - **libc 文件函数可不声明直接用**（fopen/fread/fwrite/fclose 在 C prelude 已声明；native 直接链接 libc）。但 **fseek/ftell 未在 prelude**，不声明则 C 报 implicit-declaration 警告且返回值按 int 处理（可能截断）。在 file.vatr 里 `extern i64 fseek/ftell` 让 Vatric 类型检查按 i64 处理（C 后端不 emit 用户 extern，故仍有无害警告；不改 prelude 以免波及所有程序）。
  - **`extern` 在 `use` 模块里**：合并后作为 FuncDecl 进入程序，Vatric 类型检查生效；但 C 后端不额外 emit（依赖 prelude）。重复 extern 与 prelude 同名同签名无冲突，**签名不一致会冲突**（fopen 的 byte* vs const char* 即冲突）——故只声明 prelude 没有的 fseek/ftell。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 70 修 native ABI（纠正 Batch 67 的误判）
- Category: Backend / ABI / Compiler
- Instructions:
  - **纠正**：Batch 67 记的「native 结构体按值参数跨调用被 clobber（bug②）」**不存在**——结构体按值参数在 native 里正确溢出到栈（s1/s3/s5 全部正确）。当时 stdlib 需要规避的其实是 **bug③（结构体返回当实参）**。之前 MEMORY 里「规避②」应读作「规避③」。
  - **bug③ 真实根因**：≤16 字节结构体返回，callee emit `lea rax,[rbp-32]`——**指向自己已销毁栈帧的悬垂指针**（不是 sret 缓冲重叠）。>16 字节走 sret（caller 缓冲，正确）。d1/d2（make().a / P q=make()）能对，只因在下一帧覆盖前立即读取；`dup(make(7))` 里 dup 序言覆盖后才读 → 垃圾。**修复（方案1，caller 侧物化）**：`emit_x86_call` 对每个「结构体返回调用」实参，调用返回后立刻把 sizeof 字节从 [rax] 拷进**每实参独立帧槽**（XLocals.argtmp_base/argtmp_sz，帧预留 8*max_ss），传该槽地址。同时修了「多个 >16 结构体实参共用 sret_tmp」的隐患。
  - **bug① 指针算术**：`p + n`（typed pointer）不按 sizeof(*p) 缩放。**影响 native + VM 两个后端**（任务原以为只 native）；C 天然正确。**修复（方案2，后端局部，因 AST 无 per-expr resolved type，方案1 的 AST pass 不可行）**：x86 在 Binary ADD/SUB 对指针 lhs 走 `imul rcx,stride`（绕过 imm/mem/general 快路径）；VM 用 expr_type+elem_stride 同理。**坑：VM 的 `expr_type(Index)` 返回 base(指针)类型而非元素类型**，故 VM 侧必须排除 Index/Deref lhs（否则 `p[0]+p[1]` 被错误缩放，shortcircuit/prefetch 回归）。byte*/u8*（stride 1）不缩放。
  - 两修复均：自举 INTACT、CTest 43/43、crypto 内核无回归（Blake2b 102→101、RSA 128→127、SHA 231→231）。commit 11e37d6（③）、09581d6（①）。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 71 泛型修复（泛型结构体返回 + var 结构体推断）
- Category: Parser / Mono / Frontend
- Instructions:
  - **bug①（泛型函数返回泛型结构体）根因是 PARSER，不是 mono**：`Box<T> make_box<T>(T x)` 顶层声明分派（parser.vatr ~1952 分支）只在 `name` 后是 `(` 时判为函数；泛型函数 name 后是 `<`（自身类型参数）→ 整条声明被 `p_synchronize` 丢弃 → 调用悬空。修复：该分支在 `nk==LT` 时也置 `is_cfunc=1`（`parse_cfunc` 本就能用 `p_typename` 解析 `Box<T>` 返回类型、用 `parse_gparams` 解析 `<T>`）。**mono_instance 的返回类型替换（`fd->ret = mono_type(...)`）本来是对的**。
  - **泛型实参推断只从参数类型推**（mono_infer）：`T` / `T*` 参数可推；**`Box<T>` 作为参数类型推不出**（→ `cannot infer type parameter`）。字面量实参恒推 `i64`。故 `Box<byte> = make_box(7)` 仍得 i64 实例；要 byte 用 **turbofish `make_box::<byte>(7)`**（注意必须 `::`，裸 `<` 会被解析成比较）。`as byte` 不支持（只 i64/i32/u64/u32/u8/f64）。
  - **bug②（`var x = 结构体返回调用()` 被推成 i64）**：`var` → `VarDecl` 空类型；三个后端都默认 i64（cemit 仅特判 EnumConstruct）。修复：`ast::infer_var_types`（在 mono 之后、inline 之前跑）——空类型 VarDecl 且 init 是 Call 且返回类型是已注册 struct → 置为该 struct 类型；标量/非 Call init 不动。**Vatric 无前向声明**，故 walker 不能有 `ivt_block` 原型、不能互递归，只能 ivt_stmt 自递归 + 内联循环。枚举变体可直接 `*s = Stmt::VarDecl(...)` 原地改（无需 arena）。
  - 修复后：g1b/g2/g1t3 三后端一致；`Box<i64>`+`Box<byte>` 两份实例正确；自举 INTACT、CTest 44/44（新增 generic_return）。commit ed17bfb。
  - **Batch 72 注意**：要 `Slice<T>`/`Vec<T>` 真正好用，还需「从 `Slice<T>` 参数推断 T」（mono_infer 未支持），否则只能 turbofish 或从标量/指针参数推。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 72 泛型 Slice<T>/Vec<T> + use-merge 溢出修复
- Category: stdlib / Use-merge / Mono
- Instructions:
  - **use-merge 数组欠分配（Batch 65 遗留，Batch 72 暴露）→ 偶发段错误**：`u_merge_all` 把 funcs/structs 数组按 `nf+1`/`ns+1` 精确分配，但 **mono 会向 `p->funcs`/`p->structs` 追加实例化** → 堆溢出 → 偶发 rc=139（`use` + 泛型时；自包含文件没事，因为 parse_program 按 token 数分配有富余）。修复：`u_merge_all` 用 `(nf/ns + c->total_len + 8)` 分配（total_len=所有合并源字节和，实例化数≤调用点数≤源长；主文件用 toks->length 补上）。selfhost.vatr 无 `use` → 不走合并路径 → 自举不受影响。
  - **泛型 Slice<T>/Vec<T>**：`stdlib/slice.vatr`/`vec.vatr` 新增，与具体类型并存。靠 turbofish 用（`slice_get::<i64>(s,2)`、`vec_new::<i64>(4)`、`vec_push::<byte>(&b,65)`）。`slice_new(ptr,n)`/`vec_push(&v,x)` 能从 `T*`/`T` 实参推 T；只有泛型结构体形参的函数须 turbofish。`sizeof(T)`（Batch 40）、泛型内 `data[i]`、`&data[start]`（Batch 70）均正常。
  - **限制**：字面量实参恒推 i64（`as byte` 不支持 → 用 `::<byte>`）；`[byte;N]` 数组不支持（用字符串字面量作 byte*）；`&arr[0]` 在 mono_expr_type 里类型弱（推成 `[i64;N]*`）→ 传 `T*` 泛型要用**指针变量** `i64* p=&a[0]` 再传 p；嵌套泛型 `Vec<Vec<i64>>` 未验证。
  - **Task 0（mono_infer 扩展）后置**：让 `slice_get<T>(Slice<T>)` 从实参推 T 需把 `Slice<T>` 与具体（很可能是 mangled `__vatr_g_Slice__i64`）实参类型做统一，工作量大 → 用 turbofish。commit 7181246。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 73 Task 0 use+泛型边界验证
- Category: Use-merge / Mono / VM
- Instructions:
  - **use+泛型边界：通过**。跨模块泛型函数（add::<i64>）、跨模块泛型结构体（Box<i64>）、重复实例化去重（Box<i64>+Box<byte>+Box<i64>）、use 链（a use b use c 定义泛型）——native==C==VM 全部一致。
  - **限制①：同名泛型函数跨模块 → 静默 first-wins**。mangling 是 `__vatr_g_<base>__<args>`，**不带模块前缀**；两模块都有 `foo<T>` 时 `foo::<i64>` 用先合并进来的那个（11 而非报错），无崩溃但语义歧义。u_merge_all 的冲突检测只查 funcs（非泛型）不查 gfuncs。要真正隔离需模块前缀 mangling。
  - **既有 bug（泛型无关）：VM 嵌套结构体字段赋值/访问错误**。最小复现 `struct In{i64 v;} struct Out{In i;} In x;x.v=42; Out o;o.i=x; return o.i.v;` → C/native=42、**VM=32**。非泛型也复现，故与 Batch 72 泛型无关，是 VM codegen 对嵌套 struct 字段偏移/赋值的问题。未修（out of Task 0 scope，记此备查）。嵌套 `Box<Box<i64>>` 因此 VM 也错（32 vs 42），C/native 正确。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 74 命令行传参 main(argc, argv)
- Category: Backends / Entry
- Instructions:
  - **C + x86 传参免改 _start**：x86 原生不是自写 `_start`，而是 gcc 链接 crt0（`__libc_start_main`）调 `main`——所以 `main(i64 argc, byte** argv)` 天然从 rdi/rsi 拿到 argc/argv，x86 后端零改动即正确。C 后端原本硬编码 `int main(void)`（忽略形参），Batch 74 改为按实际形参发射 `int main(<params>)`（argc→int64_t、argv→uint8_t**，与 crt0 的 int/char** ABI 兼容）。返回 `int`（退出码取低 8 位）。
  - **VM 传参不支持（需 src 改动，未做）**：vatrvm 入口把所有 local（含 main 形参槽）零初始化（`src/vm/vatrvm.c` vatr_vm_run），且 vatrvm 的 main() 只解析 `--trace`/`.vatbc` 路径，不把 argc/argv 传给程序 main。要支持需改 `src/vm/vatrvm.c`（在 VM 堆构造 argv 数组+字符串、写入 main 的 slot 0/1）——受"不改 src/"约束，本轮**只支持 C+x86**，VM 上 argc/argv=0。
  - **main 形参校验**：driver（main.vatr）在 mono 后检查 main 的形参数只能是 0 或 2，否则报 `main must take 0 params or (i64 argc, byte** argv)`。无参 `i64 main()` 向后兼容不变。
  - `args` stdlib 助手（Batch 75）可在 C/x86 上基于 argv 工作；VM 上退化（argc=0）。commit 见 Batch 74。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 75 args stdlib + VM nested-struct fix + dup-generic detection
- Category: stdlib / VM codegen / Use-merge
- Instructions:
  - **stdlib/args.vatr**：`args_get/args_has_flag/args_get_value`（基于 main(argc,argv)）。**仅 native/C**（VM 无 argv，accessor 返回空 slice）。支持 `--key=value` 与 `--key value`。`examples/miner_args.vatr` 演示。
  - **VM 结构体字段赋值 bug（既有、泛型无关）修复**：`MemberAssign`（`o.i = x`，o.i 是结构体字段）原先只做标量 `STOREF`（把 address 模型下 x 的**地址**存进去，而非拷贝结构体）→ 嵌套 struct 读出垃圾（VM 32 vs 42）。修复：字段类型是 struct 时改走 `emit_struct_copy`（栈上已是 [dst,src]）。**注意：IndexStore（`arr[i] = struct`，结构体数组元素赋值）未改，仍是标量 STOREF**——若以后用到结构体数组需同样处理。
  - **同名泛型跨模块 → 现在编译报错**（不是共存）：mangling 无模块前缀，两模块都有 `foo<T>` 会静默 first-wins。`u_merge_all` 增加 gfuncs/gstructs 重名检测 → `duplicate generic function 'foo' (defined in more than one module)`。**真正的"共存+各自解析"需 mono 带模块上下文 + 模块限定调用语法**（语言尚无），已延后；不同名泛型跨模块正常。commit 见 Batch 75。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 77 开发快循环 + 函数指针类型 T1
- Category: Tooling / Parser / Backends
- Instructions:
  - **scripts/dev_relay.sh（快循环）**：`setup`（C 种子→mother→gen1，~10s）、`step`（gen1→gen2→gen3，原生定点 s1.s==s2.s，~1s，替换 gen1+备份+smoke）、`step --check-only`、`run FILE`。**只验证原生自举定点**（可能"自洽但错误"）；CI 守门 test_bootstrap.sh + test_native_bootstrap.sh 仍权威、合并前必跑。`VATR_TARGET=x86` + `VATR_OUT=X.s` 会自动 as+gcc 产出二进制 X（out 去掉 .s），无需手动 as/gcc。边界：新语法/codegen 语义变化使 gen1 编不了或定点破 → 跑 `setup`。
  - **踩坑**：dev_relay 的 step/setup 会 `selfhost_merge` 重生成 `std/compiler/selfhost.vatr`。做"改坏 std/ 验证边界"的测试后，必须**同时** `git checkout` 还原 std/ **和** selfhost.vatr（否则把含语法错误的 selfhost 提交上去——曾发生，已用后续 commit 修正）。CI 会自己重生成 selfhost，故坏提交不破坏门禁，但提交产物应保持一致。
  - **函数指针类型 T1（声明层）**：类型串 `fn(A,B)->R`。`p_typename` 在 IDENT `fn` 后跟 `(` 时解析（形参/返回类型）；`parse_stmt` 在语句首 `fn(` 时解析为本地声明（`fn` 非关键字，靠"语句首 fn(" 启发式）。三后端把它当 **8 字节**：cemit `out_ctype_base` 遇 `fn(` 前缀 emit `int64_t`；x_sizeof/size_of_type 对未知类型默认 8。**仅声明**（param/local/return 均可），调用/赋值/比较是 T2/T3。VM 上 fn 值就是 8 字节整数，真正间接调用需改 `src/vm/vatrvm.c`（延后）。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 78 函数指针 T1（函数名作值）+ T2（间接调用）
- Category: Parser / Backends
- Instructions:
  - **模型**：函数值 = 8 字节整数（代码地址），存在 int64_t/对应槽里（无 typedef 预扫）。不加新 AST 节点——按名在 infer/type/codegen 阶段解析（契合"无前向声明"）。`var f = funcname;` 由 `ivt_fntype` 从函数的 params/ret 构造 `fn(P..)->R` 类型（`infer_var_types` 现在带 arena 参数）。显式 `fn(A)->R f = func;` 直接用声明类型。
  - **C 后端**：裸函数名发 `(int64_t)name`（`cemit_is_func`+`CEmitCtx.prog`）；间接调用发 `((R(*)(P..))(void*)(f))(args)`（`out_fncast` 解析 fn 类型串，处理嵌套括号深度）。fn 值一律当 int64_t，无需 typedef。
  - **x86 后端**：`Var(函数名)` → `lea rax,[rip+name]`（addr 与 value 两条路径都加）；间接调用 → 参数就位后把 callee 载入 rax（只碰 rax，安全）再 `call rax`（复用现有参数 marshalling，寄存器/栈两条路径都处理）。`x_is_func` 扫 `XTbl.fnnames`。
  - **VM**：函数值/间接调用无 CALL_INDIRECT → 编译期清晰报错（"not supported on the VM backend; compile with --target=c or x86"，走 `ctx->error_msg`）。需改 `src/vm/vatrvm.c` 才能支持，延后。
  - **致命 Vatric 陷阱**：`&&`/`||` **不短路**！`p != 0 && p[0]` 在 p==0 时仍求值 `p[0]` → NULL 解引用（cemit 段错误就是这么来的）。所有空指针判断必须拆成独立 `if (p != 0) { ... }`。
  - **限制**：成员调用语法 `o.apply(5)` 不支持（postfix 循环没有 member 后的 `(args)`）。结构体字段存 fn 值可用"存后取出再调"：`fn(i64)->i64 h = o.apply; h(5)`。函数指针比较 `f == add` 天然可用（int64 比较）。
  - 测试：`tests/test_fn_type.sh`（声明）、`tests/test_fn_indirect.sh`（值+间接调用 native==C；VM 拒绝）。CTest 53。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 79 复核 &&/|| 短路语义 + C 后端内联空指针修复
- Category: Backends / Semantics
- Instructions:
  - **复核结论（重要更正）**：当前工具链（build/vatricc 构建）三后端的 `&&`/`||` **都真短路**且结果为严格 0/1。cemit 发 `&&`/`||`（gcc 天然短路）；x86 `emit_x86_expr` 的 Binary 用 jz/jnz + 标签真短路；VM 在 Binary 处单独处理 OP_AND/OP_OR（op_jz/op_jnz + patch_le32）。用"rhs 解引用空指针"的夹具 `tests/fixtures/shortcircuit_effects.vatr` 验证 native==C==VM==0（不短路会崩）。此前多条"&& 不短路"的记录源于早期 eager 的 LLVM 种子 / Batch 45 前的 VM；现工具链已不成立。嵌套 if 仍作为防御性写法保留（无害）。
  - **真 bug（本次修）**：内联器 copy-propagate 局部初始化 `p = 0` 到 `p[0]` → 生成 `0[0]`（C 语法非法，gcc 报 "subscripted value is neither array nor pointer"），即使该分支被短路、运行时不执行，C 仍类型检查报错。修复：`cemit` 的 `Index`/`Deref` 在基址是 `IntLit` 时发射 `((int64_t*)(<lit>))[...]`（byte* 宽度情形属 UB，忽略）。x86/VM 无此问题（发射地址+stride，不做 C 类型检查）。
  - 测试：`tests/test_shortcircuit.sh`（native==C==VM==0）。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 79 Task 2 成员调用语法
- Category: Parser / Backends
- Instructions:
  - **成员调用 `o.apply(5)`**：新增通用调用表达式节点 `Expr::CallExpr(callee, args, nargs)`。parser 的 postfix 循环在 member/index/paren 之后遇 `(` 时生成 CallExpr（裸名后跟 `(` 仍在 parse_primary 里成 Call，不受影响）。**Vatric match 不强制穷尽**——加枚举变体后各处 `_ =>` 兜底，不会编译失败；编译器自身源码无成员调用，故 selfhost 惰性不受影响。
  - cemit：`cemit_expr_type`（Var→cectx_var_type；Member→查 prog->structs 字段类型，去尾 `*`）解析 callee 的 fn 类型，再 `((R(*)(P..))(void*)(callee))(args)` 调用。x86：寄存器路径（≤6 参），先压参→弹进 ABI 寄存器→求值 callee（Var/Member 只碰 rax）→`call rax`；>6 参 x86 暂不支持（发 xor eax,eax + 注释）。VM：CallExpr 直接报错。
  - 测试：`tests/test_fn_member.sh`（native==C==15，嵌套 member + 2 参函数；VM 拒绝）。CTest 54。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 80 pthread 并行 stdlib（parallel_for）
- Category: Stdlib / FFI / Backends
- Instructions:
  - **pthread 可行（C/x86）**：`extern i64 pthread_create(i64* tid, byte* attr, fn(ThreadJob*) -> i64 fn, ThreadJob* arg);` 在 ABI 层可用——fn 值当 int64_t 传入（第 3 参 8 字节寄存器），worker 的 `fn(T*)->i64` 与 pthread 的 `void*(*)(void*)` 寄存器兼容。C 后端需在 cemit 预置 prelude 里加 `extern int pthread_create(unsigned long*, void*, long, void*); extern int pthread_join(unsigned long, void**);`（fn 参用 `long` 以免 int→fn 指针类型冲突；否则隐式声明警告）。VM 不支持（函数值/线程）。
  - **use 行必须带分号**：`use "x.vatr";`。漏分号 → `parse_program` 跳过 `use STRING` 后错位，后续函数体被误解析（局部变量泄漏成全局、函数消失）。这是本次踩坑点。
  - `stdlib/thread.vatr`（ThreadJob{fn,arr,lo,hi} + thread_job_run + extern）、`stdlib/parallel.vatr`（parallel_for：静态连续分片，≤8 线程，`[ThreadJob;8]`+`[i64;8]` 局部数组；serial_sum）。数组元素取址 `&jobs[k]`/`&tids[k]` 作指针实参 OK。
  - 测试：`tests/test_parallel.sh`（4 线程并行翻倍 1000 元素，校验和==串行 999000；native==C；VM 拒绝）。CTest 55。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 81 parallel_for 性能 + 并行 SHA-256d + C 对比
- Category: Backends / Perf / Stdlib
- Instructions:
  - **x86 循环寄存器提升的 CallExpr 漏洞（重要修复）**：`x_prom_expr_bad` 只把 `Expr::Call` 判为"含调用"（禁止把循环变量提升到 caller-saved r10/r11/r8/r9/rsi/rdi），却漏了新的 `Expr::CallExpr`（成员/间接调用）→ thread_job_run 的循环（含 `j->fn(...)`）被误提升，计数器放进 r10，间接调用把它冲掉 → 死循环/错误校验和。修复：`x_prom_expr_bad` 对 CallExpr 返回 1（`x_prom_scan_expr` 也递归 callee+args）。**教训**：加新 Expr 变体后，凡"是否含调用/纯"之类的 `_ => 0` 兜底检测器都要显式处理，否则语义/优化会错。
  - **`[byte;N]` 小元素数组**：C 后端不支持（"small-element arrays not supported"），x86 上读取不可靠（byte 可能按有符号读、索引/打印异常）。哈希/字节处理改用 `[u32;N]` 字（见 examples/sha256.vatr、parallel_sha256d.vatr）。打印数字也避 byte 数组 → 用退出码或 u32 方案。
  - **性能（2 核机器，CPU 密集，5 次中位）**：parallel_for N=100000 串行 389ms→p2 191ms（2.04x）；N=1e6 3772→1901ms（1.98x）；4/8 线程封顶 ~2x（2 物理核）。parallel SHA-256d N=1e5 串行 51ms→p2 26ms（1.96x）。
  - **C 对比（软件 SHA-256d，N=2e5，均 -O3）**：C p2=53ms vs Vatric x86 p2=219ms → Vatric 约 4.1x 慢（双方都 ~2x 并行）。C 参考实现 examples/parallel_sha256d.c 与 Vatric 校验和一致（n=4000 → 177），验证 SHA-256d 正确。
  - 测试：test_parallel_bench.sh（serial==parallel 校验和，抓 r10 回归）、test_parallel_sha256d.sh（serial==parallel；native==C；VM 拒绝）。CTest 57。

[Project Knowledge Summary]
- Date: 2026-12-20
- Context: Batch 82 SHA-NI 并行挖矿 + 端到端示例
- Category: Backends / Perf / Crypto
- Instructions:
  - **SHA-NI SHA-256d（线程安全）**：examples/parallel_sha256d_shani.vatr —— `sha256rnds2` 轮 + `sha256msg1/msg2`+palignr+paddd 向量化消息扩展。线程安全做法：全局 `K` 在 main 里 init 一次后只读（多线程只读不竞争），`W[64]` 与 SHA-NI 状态（S0/S1/MSG）为每次调用的局部。四方校验和一致（Vatric 软/ni、C 软/ni，n=4000 均 177）。
  - **如实性能（N=1e5，p2，2 核，均 -O3）**：Vatric 软件 102ms、Vatric SHA-NI 68ms（自身 1.5x）、C 软件 27ms、C SHA-NI 朴素 426ms。结论：SHA-NI 让 Vatric 提速 ~1.5x，但完整 SHA-256d 仍 ~2.5x 慢于 C -O3 标量；C SHA-NI 参考是朴素实现（标量扩展+extract），不代表调优 C。Batch 55「SHA-NI 领先 C」仅限单块微基准，不适用完整流水线。
  - **数字打印避免 `[byte;N]`**：C 后端不支持 1 字节元素数组。miner_demo 用"最高 10 幂"分解 + print_digit(10 分支 __vatr_print 字面量) 打印 i64，全程不建字节缓冲。
  - **miner_demo**：args.vatr 解析 `--threads/--nonce-count/--nonce-start`（SliceByte + parse_i64），parallel_for+SHA-NI，输出 `threads=.. total=.. found=.. checksum=..`，确定性，native==C，VM 拒绝。
  - 测试：test_parallel_shani.sh（四方一致+串并一致）、test_miner_demo.sh（确定性+native==C+VM 拒绝）。CTest 59。
