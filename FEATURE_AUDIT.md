# FEATURE_AUDIT — Vatric 优化/特性有效性审计 (Batch 114)

本审计对编译器与后端中的每个优化/特性，在**适用负载**上做「启用 vs 禁用」对照，
判定其状态：**有效 / 摆设 / 帮倒忙 / TBD / 无法独立审计**。

## 方法

- 工具链：用 `build/vatricc` 构建 mother 自举编译器一次，之后用同一 mother 生成各变体。
- 后端：x86-64 native（`VATR_TARGET=x86`）+ C（`VATR_TARGET=c` → `gcc -O3`）作参照。
- 开关：`VATR_OPT=0|3|4`、`VATR_RA=1`（其余隐式特性见各项说明）。
- 计时：同机 Release，`date +%s%N`，**中位 5 次**；校验和用进程 exit code 校验一致。
- 机器：2 核；CPU 支持 `aes/sha_ni/avx2/avx512f`；gcc 12.2。

## 核心矩阵（x86 native，ms，中位 5）

| 负载 | opt0 | opt3 | opt4 | RA(opt3) | C-O3 | calls(opt0→opt3) | s_lines(opt0→opt3→RA) |
|---|---|---|---|---|---|---|---|
| sha256_bench (200k) | 231 | 234 | 231 | 231 | 78 | 6→6 | 1450→1450→1437 |
| aes_bench (100k) | 355 | 312 | 312 | 312 | 65 | 21→13 | 1688→1742→1742 |
| blake2b_bench (100k) | 102 | 51 | 51 | 51 | 19 | 11→2 | 1206→1496→1482 |
| randomx (K=65536) | 175 | 175 | 175 | 175 | 53 | 15→14 | 7219→7193→7048 |

关键观察：**opt0→opt3 只在含可内联小函数的负载上有效（blake2b/aes）；opt4==opt3（不动点）；RA 对所有负载 perf 无变化。**

## 状态总表

| # | Feature | 状态 | 关键数据 |
|---|---|---|---|
| 1 | opt3 内联（single-use / 小函数） | **有效（blake2b/aes）/ 摆设（randomx/sha256）** | blake2b 102→51ms(-50%,calls 11→2)；aes 355→312(-12%,calls 21→13)；randomx 175→175；sha256 231→231（rotr 在 opt0 已内联） |
| 2 | opt3 常量折叠 / DCE | **有效（始终生效）** | `2+3*4-1` → `mov rax,13`（opt0 即折叠）；`optimize_program` 所有 opt 级都跑，无法关闭对照 |
| 3 | opt3 CTFE（pure function） | **摆设（本批负载未触发）** | 仅 `opt>=3 && 程序含 pure fn`；四个 bench 均无 pure fn → 不触发 |
| 4 | opt3 branch-leaf 内联 | **有效（blake2b/aes，与#1合并）** | 仅 `opt>=3`；收益计入 opt0→opt3 差异，无法与#1单独隔离 |
| 5 | -O4 迭代优化 | **摆设** | opt4==opt3 全负载（51/312/231/175）；opt3 已不动点，无交叉 pass 机会 |
| 6 | #unroll(N) | **有效但极小** | 短体微基准 19→18ms(-5%)；SHA(Batch105) 231→234 中性——循环开销非瓶颈 |
| 7 | VATR_RA=1 线性扫描 RA | **摆设（这些负载）** | ra==opt3 全负载（231/312/51/175）；仅 s_lines 略减；randomx 动态 `r[d]` 无法分配寄存器 |
| 8 | RA memory operand folding | **有效（sha256d,Batch100）/ 摆设（randomx）** | randomx ra mov 5953→5848(-105) 但 perf 175 不变，folding mem-op 形式=0（动态索引无折叠机会）；Batch100 sha256d 516→433ms |
| 9 | RA coalescing | **摆设（size↓ perf flat）** | ra s_lines 略减（sha256 1450→1437），perf 不变 |
| 10 | xmm 循环驻留 / SHA-NI（v4） | **有效** | 软件 40ms → SHA-NI 27ms（**1.48x**，sha256rnds2 命中）；Batch55 49→22 方向一致 |
| 11 | 常量下标折叠（Batch 59） | **有效（始终生效）/ 无法独立关闭** | K 表 init 折叠为 imm 直接存储（`mov rax,1116352408`） |
| 12 | 循环变量提升（Batch 61 caller-saved） | **有效（fires）/ 收益无法独立测量** | sha256 opt3 提升循环变量到 `r10`（r10×22）；始终开启，无对照 |
| 13 | 指针算术缩放（Batch 70） | **摆设 / 负载不匹配** | 未发出融合 scaled 寻址（`idx_scale=0` 全负载）；元素缩放走 `imul×8`（sha256 2 处） |
| 14 | 跳转表 | **TBD** | Batch113 实测仅值 ~9ms（55 vs 64ms），未实现 |
| 15 | SHA-NI 内建 | **有效** | 见#10；fixture rc=191，native==C，VM 拒绝 |
| 16 | AES-NI 内建 | **有效（路径确认）** | `aesenc×2 + aeskeygenassist×1` 发射；fixture rc=29；无专用 AES perf bench |
| 17 | prefetch / alloc_huge | **有效（正确发射）/ perf 中性** | prefetch `prefetcht×4`（rc=0 语义保持）；alloc_huge `mov r10,0x40022`(=MAP_PRIVATE\|MAP_ANON\|MAP_HUGETLB)+回退 |
| 18 | parallel_for | **有效** | serial 40ms → p2 21ms（**1.90x**）→ p4 20ms（2 核上限） |

## 摆设 / 待办项：原因 + 修复建议

- **#3 CTFE 未触发**：四个 bench 无 `pure` 函数，pass 直接跳过。→ 需构造含 pure fn 的负载（如编译期可求值的常量表）单独验证；否则维持现状。
- **#5 -O4 摆设**：opt3 已到不动点（`ast_hash` 一轮即不变），迭代无新增机会。→ 无修复必要；保留作保险。
- **#7 RA 摆设**：randomx 热循环 `R[d]/R[a]` 为**运行期动态索引**，无法分配寄存器；sha256/aes/blake2b 多数函数含数组/调用，RA 回退累加器（s_lines 仅微降）。Batch100 的「RA 帮倒忙（433>400）」现已持平（folding 后不再更差），仍未反超。→ 根治需消除动态索引（如按寄存器号展开，代价是分发开销，Task2 已判定不划算）或提升 RA 对数组的处理。
- **#8 folding 对 randomx 无效**：动态索引下无 `[base+idx*scale]`/setcc 折叠机会（实测 mem-op folding 形式=0）。→ 与#7 同源；静态可展开的索引才有机会。
- **#9 coalescing 摆设**：仅减少少量 mov/行数，perf 由内存访问而非指令数决定。→ 保留，无独立收益。
- **#13 指针缩放未触发**：这些负载的数组元素缩放走 `imul×8 + add`，未融合进寻址。→ 检查 x86 后端 `arr[i]`（i 为循环变量）为何不降为 `[base+idx*8]`；可能是后续 lowering 覆盖或条件过严。
- **#14 跳转表 TBD**：Batch113 已证收益 ≤15%，且 randomx 瓶颈在栈式 codegen（Vatric 178ms > gcc -O0 105ms），非分发链。→ 低优先级。

## 结论

- **真正有效且收益可观**：#1 内联（crypto 多小函数负载，最高 -50%）、#10/#15/#16 NI 硬件加速（1.5x）、#18 parallel_for（2 核 1.9x）。
- **有效但收益微小/始终生效无法对照**：#2/#11/#12 常量折叠/下标折叠/循环提升、#6 #unroll。
- **摆设**：#3 CTFE（无负载）、#5 -O4（不动点）、#7/#8/#9 RA 系（动态索引/内存受限）。
- **帮倒忙**：本批未发现（RA 已从历史 -8% 翻正为持平）。
- **最大机会**：randomx/sha256 的 x86 native 落后 C 达 3~3.6x，根因是**栈式 accumulator codegen**（比 gcc -O0 还慢），非任何单点优化。这是下一个真正的大杠杆（需 RA/寄存器分配质量提升，属独立大批次）。

## Batch 115 — Feature 冻结决策

| # | Feature | 决策 | 理由 |
|---|---|---|---|
| 3 | CTFE | 保留（标注范围） | 有效且已测（`test_ctfe.sh` 证明 fold 成常量、无调用）；仅 pure fn 负载触发 |
| 5 | -O4 | 保留（安全网，标注） | 已测幂等/收敛（`test_o4.sh`）；当前负载 opt3 已不动点，暂无收益 |
| 7/8/9 | RA/folding/coalescing | 保留（opt-in，标注） | 正确性已测（`test_ir_ra*`）；动态索引负载持平；folding 在 sha256d 496→357 mov 有效；删除有分歧→见报告 |
| 14 | 跳转表 | **DROP** | 最多恢复 ~9ms（≤15%），randomx 瓶颈非分发链 |

结论：**无代码删除**——5 项"摆设"均非死代码（各有正确性/生效测试；RA 被 selfhost 引用且 opt-in）。本批以"标注适用范围 + 准入规则"（见 `TECH_DEBT.md`）固化。

## Batch 120 — 热循环不变量驻留（负面结果，已回退）

思路：`VATR_HOT=1` 时把循环内**只读不变量**标量提升到 callee-saved 寄存器（扩展 Batch 61 提升：不变量用静态 count≥1 即可，因每轮执行 N 次）。原型已实现并基准（min sum/mul 循环，5×10⁷ 迭代，中位 5）：
- sum（不变量 `n` 喂 `i<n`）：OFF 35ms → HOT **48ms（+37%，更慢）**——`n` 提升到 r8 后比较失去 `cmp rax,[rbp-n]` 折叠，退化为 `mov rbx/rcx` 溢出舞蹈（每轮多 ~4 条）。
- mul（`m` 喂 imul + `n` 喂 cmp）：OFF 48ms → HOT **59ms（+23%）**。
- 纯 mul 不变量（常量上界，仅 `m` 提升）：OFF 48ms → HOT 48ms（**中性**）。

结论：accumulator 的 **mem-operand folding（Batch 100/104）已把常见不变量加载折叠进 `cmp/add rax,[mem]`（1 条）**；再提升到寄存器反而禁用折叠、引入溢出。对 foldable 不变量是回归、对 imul 不变量中性。**不采用，代码已回退**（默认路径 == Batch 61）。真正的杠杆仍是通用 accumulator codegen（Batch 116），非热循环寄存器驻留。

## Batch 121–123 — 指令调度（Reassociate / List scheduling，负面结果，止损）

假设：AST 链平衡化 + 基本块指令重排缩短关键路径（对 SHA round 串行依赖可能有实质收益）。实测（min 微基准，中位 5，opt3，先验证 left-assoc vs balanced 树等价：校验和一致）：
- additive 链 `s+i+(i+1)+(i+2)+(i+3)+(i+4)`：left **98ms** vs balanced **99ms**（0%，噪声内）。
- SHA-round-like 链 `hh+S1+ch+k+w`：left **63ms** vs balanced **64ms**（0%，噪声内）。

反汇编根因：accumulator 全程经 **`rax` 串行求值**——`mov rax,r11; add rax,[rbp-a]; add rax,[rbp-b]; add rax,[rbp-c];…` 每条都依赖上一条的 `rax`，且子表达式结果溢出到栈。AST 形状（左倾 vs 平衡）不同，但发射序列仍是一条串行 `rax` 依赖链；乱序执行无法恢复 ILP（寄存器重命名被单 `rax`/栈复用打断）。同理 list scheduling 也无空间（所有指令都依赖 rax）。

结论：Reassociate / List scheduling 对 accumulator **无收益（0%）**。据 Batch 122/123 gate（≥5% 否则回退）与「不为噪音增加复杂度」，**未实现指令列表重构(121)/Reassociate(122)/List sched(123)**，止损。根因同 Batch 116：真正杠杆是**打破 `rax` 串行 / 减少栈溢出**（通用寄存器分配或 accumulator 重构），而非指令重排。

## Batch 124–126 — 多寄存器表达式求值（分析 + 方案；本会话未实施，留给专用大批次）

这是 120–123 反复指向的"真正杠杆"：**打破 `rax` 串行**。本批做前置分析（只读），未实施（理由见末）。

**P0 temp 流向**：`emit_x86_expr` 的结果恒进 `rax`；中间操作数存 `rbx`(edepth0)/`r12`(edepth1)，`edepth≥2` 走机器 `push/pop`。SHA round 的 `S1`、`ch` 各算进 rax 再存 rbx/r12 → 串行。
**P1 寄存器池**：rax=acc；rbx+r12=op 栈；r10/r11=循环提升；r13/r14/r15=pins/vbase/resident；rcx=scratch+`cl`(shift)；rdx=`cqo/idiv`。空闲 **rsi/rdi/r8/r9（4）**，均 caller-saved，跨 `call` 会被破坏 → 仅 **call-free** 可用（`sha256_compress_soft` 无 call，正合适）。
**P2 need**：SHA round 各子表达式 Sethi-Ullman need ≈2–3；多数表达式 need ≤4，4 深寄存器栈够用，少数 spill。
**P3 风险/代价**：`emit_x86_expr` **1200 行、340 处 `rax` 硬编码**；参数化为"目标寄存器"波及所有表达式/全部 CTest；跨 call 需回退或 save/restore；`VATR_MULTIACC=1` 需成立新自举定点（stage2==stage3）。

**最小方案（若实施）**：对 call-free 函数，用 rsi/rdi/r8/r9 作 4 深寄存器累加栈；`Binary` 先求 need 大的一侧到 `rX`、另一侧到 `rY`、二地址合并（释放一个）；栈满 spill 到 `[rbp-]`；含 call 表达式回退单累加器。门控 `VATR_MULTIACC=1`，默认路径完全不变。

**为何本会话未实施**：这是 1200 行 / 340 处 rax 的参数化重写 + 跨 call/div/shift 特判 + 新自举定点，属**专用大批次**工作量。按纪律「自举链失败→最高优先级回退」「gate 不过回退」，不做半途重写以免破坏 BOOT/NAT/OPT3；默认路径零改动。列为后续 roadmap 头号项。

## Batch 125 — operand-stack 扩容（edepth 2-5→rsi/rdi/r8/r9）：实测 SHA 无溢出，止损

**纠正确认**：edepth 的存/取确实**局部集中**在 3 个函数（`emit_op_save`/`emit_op_restore_rax`/`emit_op_restore_rcx`，x86_64.vatr:1054-1074），非 340 处——Batch 124 的"340 处"是针对**多累加器（改 emit_x86_expr 目标寄存器）**，两者不同，此点判断收回。

**但实测数据否决了本方案对 SHA 的作用**（sha256_bench.s，opt3，VATR_MULTIACC 不涉及，仅做只读反汇编）：
- SHA round 热循环（`cmp rax,64` 界定的 917–1079 行）：**push/pop = 0**，操作数深度始终在 rbx(d0)/r12(d1)，从未达 edepth≥2。
- 全文件 6 个 `push rax` 全部紧跟 `pop rdi; call malloc/free`（传参），**`pop rax` = 0** → **SHA 完全没有操作数栈机器溢出**。扩 edepth（只影响 edepth≥2 的机器 push/pop）对 SHA 移除量 = 0 → **SHA 0%（gate ≥15% 未达）**。
- 对照：randomx 有 17 个真实 `pop rax`（确有溢出），但其热循环被 loop promotion 占满 6 个池寄存器（r10,r11,r8,r9,rsi,rdi）→ 无空闲；且 rsi/rdi/r8/r9 被 SSE/SHA-NI 内建当指针用，非加 guard 不能安全复用。

**结论**：Batch 125 对目标（SHA）为 0%（无溢出可移除），通用化又需内建/寄存器 guard 且被 promotion 饱和——按「未达也报告数据」+「不为噪音增加复杂度」**止损，未实施**（默认路径零改动）。真解仍是 Batch 126 的**多累加器（打破 rax 串行）**，而非操作数栈深度。

## Batch 126 — SHA-256 compress 指令级对照（只读）：差距=mov 主导（结构性）

同一 SHA-256 算法（u32 状态 / K / W / 64 轮）：Vatric native opt3（`sha256_bench.s` round 循环 1080–1308）vs gcc 12 `-O3 -fno-unroll-loops -fno-tree-vectorize`（round 循环 .L4→.L8）。**每轮一次**统计：

| 类别/轮 | Vatric opt3 | gcc -O3 |
|---|---|---|
| 总指令 | **229** | **38** |
| 算术 (add/xor/and/or/shl/shr/sar/rol/ror) | 47 | 24 |
| mov 家族 | **174（75%）** | 10（26%） |
| 其中 reg-reg / 带内存 | 156 / 18 | ~0 / (addl (%r14,%r8) 折叠) |
| 控制 (cmp/jcc/jmp) | 2 | 2 |
| 旋转实现 | `shl+sar+or`（18 条）| `ror`/`rol`（6 条）|

**3–5 个差异模式**：
1. **mov 主导（决定性）**：Vatric 174 vs gcc 10，多出 ~164 mov/轮 —— 全部来自「每操作经 rax 中转 + rbx/rcx 溢出舞蹈」。这是 6× 指令差距的主体。
2. **状态落栈 vs 驻寄存器**：Vatric 状态/临时经 `[rbp-]`/rax；gcc 全在 r8–r13/esi/edi（状态 0 次 load/store）。
3. **旋转指令选择**：Vatric 的 maskless `rotr=(x>>n)|(x<<(32-n))` 命中不了现有「带 mask」旋转 peephole → 发 `shl+sar+or`(3)；gcc 发 `ror`(1)。差 ~12 条/轮（≈5%，次要）。
4. **u32 截断开销**：Vatric 额外 `and`/`movabs`（u32 掩码 + 64-bit 常数）。

**结论（数据说话）**：差距**主要由 mov 主导**（75%），根因是「所有 temp 经 rax 中转」的结构性设计 → 针对性修复只能是 **Batch 124 多累加器（目标寄存器直写，减 mov）**，即那个大改。**非**调度（122：0%）、**非**操作数栈深度（125：0%）、**非**寄存器容量（load/store 仅 18 vs mov 156）。旋转指令选择是独立的次要 ~5% micro-win（maskless rotate 风险中，未做）。故本批**不改代码**（真解是大改，且 <15%），数据记入 `TECH_DEBT`（结构性上限已证）。
