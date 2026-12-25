# Vatric

挖矿负载自举语言 Vatric：一个从词法/语法/类型检查到 LLVM 后端（C11、LLVM-C API）的完整编译器。

## 构建

依赖：LLVM 14–21（`llvm-config`，头文件 + `-lLLVM`）、C11、CMake。CMake 会自动选 PATH 上最新的 `llvm-config-N`（21→14），也可显式指定：`cmake -S . -B build -DLLVM_CONFIG=$(command -v llvm-config-21)`。代码对 LLVM 17+ 的 opaque pointer 已适配（`LLVMPointerTypeInContext`/`LLVMArrayType2`），14–16 走旧 typed API。

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build   # 运行全部测试
```

### 一键自举验证（无需预装任何二进制）

`build/` 被 gitignore，但定点自举门会**按需自动构建**种子编译器与 VM。全新 clone 后一条命令即可从纯源码复现完整自举（种子编译器 → 母编译器 → 自举编译器 → 定点比对 → 冒烟）：

```bash
bash scripts/test_bootstrap.sh   # build/ 缺失时自动 cmake 构建，输出 SELF-HOSTING FIXED POINT: INTACT
```

## v1.0 特性总览

自举系统语言，三个后端（native x86-64 / C / VM 字节码），可运行真实挖矿负载。详见 `CHANGELOG.md`、`ROADMAP.md`。

- **语言**：struct / enum(载荷) / match / 指针 / 数组 `[T;N]` / 泛型(`<T>`, `::<T>`) / 模块(`use`, `::`) / `u32/i32/u64/f64` / 短路 `&&`/`||` / **函数指针**(`fn(A,B)->R`、间接调用、成员调用 `o.f(x)`、比较)。
- **后端**：native x86-64（直出机器码、SysV、结构体按值/sret、指针缩放、v4/AES-NI/SHA-NI/SSSE3）；C(gcc)；VM 字节码（无线程/函数指针/SHA-NI）。
- **自举**：三链（C 定点 / native 三阶段 / opt3）；`scripts/dev_relay.sh` ~1s 快循环。
- **标准库**：`memory/slice/string/vec/file/args/thread/parallel`（含 `parallel_for`）。
- **内核**：Blake2b、SHA-256、AES-128、RSA/umulhi、Scrypt 风格 ROMix、SHA-NI/AES-NI、并行 SHA-256d、`miner_demo`。

**已知限制（诚实）**：① 软件密码学比 C -O3 慢 ~3.8x（SHA-NI 后 ~2.5x），根因是缺完整 GPR RA + 拷贝合并（55% 冗余 mov）；② VM 不支持线程/函数指针/SHA-NI（需改 `src/`）；③ `[byte;N]` 小元素数组 C 后端不支持；④ 成员调用 >6 参 x86 未支持；⑤ 本机仅 2 核，4+ 核扩展性未验证。何时值得做 RA 见 `ROADMAP.md`。

## 命令行用法

```
vatricc <file.vatr> -o <output>            # 编译为可执行文件
vatricc <file.vatr> -emit-obj -o <output>  # 编译为对象文件
vatricc <file.vatr> -emit-llvm             # 打印 LLVM IR
vatricc <file.vatr> --emit-cuda            # 生成 CUDA 代码（GPU 骨架，见下）
vatricc <file.vatr> --backend=vm [-o out]  # 编译为 VM 字节码（.vatbc，见下）
vatricc <file.vatr> --dump-tokens          # 打印 token 流
vatricc <file.vatr> --dump-ast             # 打印 AST
vatricc <file.vatr> --dump-layout          # 打印 struct 布局
```

### `--relax-types`

默认（严格模式）下类型检查只允许**字面量**的上下文推导（如 `u64 x = 0;`、`return 0;`），
并严格禁止一切隐式窄化（大转小报错，两种模式都报错）。

启用 `--relax-types` 后额外放行**非字面量**的隐式加宽（例如把 `i32` 变量赋值给 `u64`），
编译期插入 `SExt`/`ZExt` 扩展指令。无论哪种模式，隐式窄化一律报错。

`--relax-types` 还放行**二元运算中的混合宽度操作数**：从数组取出的 `u8` 可直接与
`i64`/`u64` 做加减乘除与比较，窄侧在代码生成期自动扩展到宽侧类型，结果取宽类型，
无需手动包裹。

```
# strict: 报错（i32 变量不能隐式赋给 u64）
i32 x = 5; u64 y = x;

# relax: 通过，y 被扩展为 u64
vatricc file.vatr --relax-types -o exe

# relax: u8 数组元素 + i64 无缝运算
[u8; 3] a; a[0] = 200;
i64 big = 100000;
var t = a[0] + big;   /* 200 + 100000 = 100200 */
```

## 语法概览

源文件后缀为 `.vatr`。

### 类型

- 基础类型：`i8/i16/i32/i64`、`u8/u16/u32/u64`、`f32/f64`、`bool`、`void`
- 别名：`int` → `i32`、`float` → `f32`、`byte` → `u8`
- 指针：后缀写法 `i64* p`（即 `type* name`，`float* x`、`byte* s`）。仅支持后缀拼写；前缀写法 `*i64 p` 在解析期被拒绝。
- 解引用/取址：`*p`（读/写 pointee）、`&x`（取变量地址）
- 数组：`[i64; 100] arr;`（非 `i64 arr[100]`）
- 复合：`struct S layout(align=8) { public u64 a; }`

> **槽宽与堆分配（重要，见 TECH_DEBT #16）**：原生 x86-64 与 VM 后端用**统一的 8 字节槽**存放每个标量（`i32/u32` 也各占一个 8 字节槽，`x_stride`=8），C 后端按 C 原生宽度打包（`uint32_t`=4）。所以用 `malloc` 分配**非 byte 标量**的堆数组时，必须按 **8 字节/元素** 计算：例如 `u32* V = malloc(count * 8)`。这在三后端都正确（C 会多分配一半，无害），也是 `examples/scrypt.vatr` 的做法。注意 `sizeof(u32)` 返回的是**值大小 4**（C 原生语义），**不是**原生/VM 的数组槽宽——不要用它来定堆大小。

### 变量

```
i64 a = 10;          # 显式类型
var b = 20;          # 类型推断（默认 i32）
const float PI = 3.14;
```

`var` 必须有初始化器；`const` 绑定不可变（等价于 `is_mut = !is_const`）。

### 函数

```
[public/private] ret_type name(param_type param_name) { ... }
```

- `void main() { ... }` / `i32 main() { ... }` 为入口
- 顶层函数可带 `public`/`private`（访问控制仅解析并记录，不强制）

### 控制流

- `if (cond) { } else { }` / `while (cond) { }` —— 条件必须加圆括号，块体必须加花括号
- `for (init; cond; step) { }` —— C 风格三段式 for 循环
- `break;` / `continue;` —— 在 `while` / `for` 循环体内跳出或跳到下一轮（任务 12）

### 循环展开（`#unroll(N)`，Batch 105）

`#unroll(N)` 是写在循环前的一行指令，把紧随其后的 `while` 循环体复制 N 份，供用户显式控制
循环展开（对齐 Zig / Odin 的做法）：

```
#unroll(4)
while (i < 64) {                 // 展开成 4 份循环体，每份之间插守卫
    round(i);                    // 等价于 while 连续执行 4 次 round
    i = i + 1;
}
```

- **语义**：每份副本之间插入 `if (cond) {} else { break; }` 守卫，因此对**任意** trip count
  都正确——余数由守卫处理，不要求 N 整除循环次数。副本各包一层块，循环体内的局部声明不会重名。
- **break / continue / 嵌套**：语义与不展开完全一致（守卫在副本间重判条件）；外层展开、内层
  不展开（或各自带 `#unroll`）都成立。
- **限制**：目前只展开 `while`（`for` 由 `while` 脱糖而来，暂不展开）；`N` 必须是正整数字面量；
  **仅自举编译器支持**——C 引导种子（bootstrap seed）遇到 `#` 会明确报错（不误编译）。
- **收益**：对循环控制占比高的简单循环有潜力，并可作为未来 SIMD/向量化的 hint；但对
  crypto 这类循环体本身占主导的内核收益很小（SHA-256 64 轮 `#unroll(4)` 实测约中性，
  校验和一致）。crypto 性能仍应走 SHA-NI / AES-NI 硬件路径。

### 并行原语（CPU，pthread）

- `parallel_for i in 0..N { ... }` —— 降级为 M 个 pthread（M = clamp(CPU 核数, 1, 16)，按 N 封顶），
  每线程处理连续 chunk，主线程 join。循环变量默认为 `i64`（字面量边界时），可累加进 `i64` 标量。
- `spawn call_expr` —— 创建 pthread，返回不透明 `i64` handle
- `sync handle` —— 调 `pthread_join` 等待 handle 对应线程结束

示例：

```
i64 work(i64 x) { return x * 2; }

i32 main() {
    [i64; 100] arr;
    parallel_for k in 0..100 { arr[k] = k; }   # 并行填充，每个线程写不同位置

    i64 h = spawn work(21);   # 创建线程，h 是 handle
    sync h;                    # 等待
    return 0;
}
```

> 注意：`parallel_for` 体内若写同一共享标量（如 `t = t + k`）会数据竞争，应让各线程写**不相交**位置。

## FFI 与内存管理

### Hello World（字符串打印）

```vatr
extern public int puts(byte* s);

public int main() {
    byte* msg = "Hello from Vatric!";
    puts(msg);
    return 0;
}
```

- `extern` 声明一个**无函数体**的 C 函数（`extern [public/private] ret name(params);`）。
- 编译器内建注册了 `puts`、`malloc`、`free` 与 `__vatr_print`，可不写 `extern` 直接使用；
  若写了 `extern` 原型，以用户原型为准。
- 字符串字面量类型为 `byte*`（= `u8*`），直接指向编译期生成的真实 C 字符串，免拷贝。
- `__vatr_print(byte*)` 打印字符串并追加换行（等价于 C `puts`）。

### C 堆分配（malloc / free）

```vatr
public int main() {
    byte* buf = malloc(16);
    buf[0] = 65; buf[1] = 66; buf[2] = 67; buf[3] = 0;
    puts(buf);
    free(buf);
    return 0;
}
```

- `malloc(u64)` 返回 `void*`，可赋给任意对象指针（`byte*`、`i64*`、`float*` 等）；`free(void*)` 释放。
- AOT（LLVM）后端把 `malloc`/`free`/`puts`/`__vatr_print` 降级为对应的 libc 调用。
- VM 后端维护一个**分配注册表**（合法内存区间 = 字符串 blob + 值栈 + 每个 malloc 块）：
  - `malloc` 成功时把返回块登记，`free` 时注销；
  - `*p`/`p[i]` 解引用（读 `DEREF`、写 `STOREF`）先做边界校验，越界或悬垂指针报 `VM Runtime Error`
    并退出码 2，**绝不触发宿主机 SEGV**。

### 解引用与取址

```vatr
public int main() {
    i64 x = 42;
    i64* p = &x;
    *p = 99;          /* 写 pointee */
    if (*p != 99) { return 1; }
    return 0;
}
```

- `&x` 取变量地址，`*p` 解引用（可读可写），`p[i]` 等价于 `*(p + i)`。

## 枚举与模式匹配（带载荷）

`enum` 声明带载荷的枚举，变体可含多个载荷字段（如 `RANGE(i64, i64)`），支持无载荷变体（如 `ADD`）。

```vatr
enum TokenKind {
    INT(i64),
    FLOAT(f64),
    IDENT(byte*),
    ADD,
    SUB,
    RANGE(i64, i64)
}

i64 describe(TokenKind tk) {
    match (tk) {
        TokenKind::INT(v)   => { return v * 2; }
        TokenKind::RANGE(lo, hi) => { return lo + hi; }
        TokenKind::ADD       => { return 1; }
        _                    => { return 0; }
    }
}
```

- `E::Variant(args)` 构造枚举；`match (e) { E::Variant(binds) => { ... }, _ => { ... } }` 按 tag 分派。
- 内存布局：`i32 tag` + 对齐填充 + 载荷 union；union 大小/对齐由载荷字段最多的变体按顺序计算。
  `--dump-layout` 输出每个变体的 tag、载荷偏移与大小。
- `_` 通配臂必须最后，匹配任意 tag。
- 类型检查：match subject 必须为枚举、变体必须存在、绑定数与载荷数一致、载荷类型匹配，违规即编译报错。

枚举是**一等公民**（任务 12）：

- 可作为 `struct` 字段类型与数组元素类型（`struct Token { TokenKind kind; }`、`[TokenKind; 3] ks;`）。
- 同一枚举的两个值可直接用 `==` / `!=` 比较（按 tag 比较）。
- 构造时 `TokenKind::Variant` 可在目标类型已知处（赋值、字段初始化、数组元素）省略推导。

### 自引用结构体（任务 12）

`struct Node { public Node* next; }` 这类自引用结构体现在受支持：后端用 LLVM 命名类型 +
`LLVMStructCreateNamed`/`LLVMStructSetBody` 前向引用，构建期对自引用指针字段返回不透明命名类型，
避免无限递归。

### 字符字面量与 break/continue（任务 12）

- 字符字面量：`'a'`、`'\n'`、`'\\'`、`'\x41'`，推断为 `u8`（取 ASCII 码），支持与字符串相同的转义序列。
- `break;` / `continue;`：在 `while` / `for` 循环体内可用。AOT 后端跳到循环 end/cond（或 for 的 step）块；
  VM 后端在编译期把跳转 PC 偏移算准并回填（无运行时栈开销）。类型检查器校验 `break`/`continue` 必须位于循环内。

## 多文件模块（`use` 导入 + `::` 作用域解析）

一个 `.vatr` 文件可通过 `use` 导入其它文件，实现跨文件符号复用：

```vatr
/* math.vatr */
i64 square(i64 x) { return x * x; }

/* types.vatr */
enum Color { Red, Green, Blue }

/* main.vatr */
use "math.vatr" as math;
use "types.vatr" as types;

i64 main() {
    types::Color c = types::Color::Red;  /* 模块限定的枚举构造 */
    var s = math::square(5);             /* 模块函数调用 */
    match (c) {
        types::Color::Red   => { return s + 3; }
        types::Color::Green => { return s + 2; }
        types::Color::Blue  => { return s + 1; }
        _                   => { return 0; }
    }
}
```

- `use "path/file.vatr" as alias;` 以别名导入；省略 `as alias` 时把导入文件的公开项直接并入当前命名空间。
- 作用域解析：`alias::fn(args)` 调用模块函数、`alias::Enum::Variant` 构造模块内枚举、`alias::TypeName` 引用模块内类型。
- 符号粉碎（mangling）：别名模块的公开项重命名为 `alias$name`（如 `math$square`、`types$Color`），避免跨文件同名冲突；无别名导入不 mangling。
- 循环依赖检测：`A 导入 B 且 B 导入 A` 编译期报 `circular use`。
- 内部引用重写：模块内对自身符号（函数/结构体/枚举/类型/枚举构造/调用）的引用随导入一并重命名。

### 标准库（手写 Vatric）

`stdlib/` 下提供以 `use` 导入的基础库（C 风格自由函数 + `self` 首参）：

- `stdlib/memory.vatr`：`Arena`（`data: byte*`、`length/capacity: u64`）；`arena_new` / `arena_alloc` / `arena_free`，容量不足时 `malloc` 翻倍并循环拷贝。
- `stdlib/dynamic_array.vatr`：`VecInt`（`data: i64*`、`length/capacity: u64`）；`vec_new` / `vec_push` / `vec_get` / `vec_len` / `vec_free`。
- `stdlib/thread.vatr`：pthread 薄封装（`ThreadJob` 区间任务 + `thread_job_run` + `pthread_create`/`pthread_join` 的 extern 声明）。仅 native/C。
- `stdlib/parallel.vatr`：`parallel_for(threads, arr, n, f)`（静态分片，每线程对 `arr` 的一段施加 `f`，最多 8 线程）与 `serial_sum`。依赖 `stdlib/thread.vatr`；VM 后端不支持（含函数值/线程）。

```vatr
use "../../stdlib/parallel.vatr";

i64 dbl(i64 x) { return x + x; }
i64 main() {
    i64 n = 1000; i64* a = malloc(n * 8);
    i64 i = 0; while (i < n) { a[i] = i; i = i + 1; }
    parallel_for(4, a, n, dbl);              // 4 线程并行翻倍
    return serial_sum(a, n) == 999000 ? 0 : 1;
}
```

> 注意：`use` 行**必须带分号**（`use "x.vatr";`）。漏写分号会让 `parse_program` 误解析后续函数体。

```vatr
use "../../stdlib/dynamic_array.vatr" as vec;

i64 vec_sum() {
    var v = vec::vec_new();
    i64 i = 0;
    while (i < 1000) {
        vec::vec_push(&v, (i * i) % 100);   /* 动态构建 */
        i = i + 1;
    }
    i64 s = 0;
    u64 j = 0;
    while (j < vec::vec_len(&v)) {
        s = s + vec::vec_get(&v, j);
        j = j + 1;
    }
    vec::vec_free(&v);
    return s;
}
```

## 函数指针（Batch 78）

函数类型写作 `fn(A, B) -> R`（无空格）。裸函数名在表达式位置即"函数值"（代码地址，占 8 字节）：

```vatr
i64 dbl(i64 x) { return x + x; }
i64 inc(i64 x) { return x + 1; }
i64 apply(fn(i64) -> i64 f, i64 x) { return f(x); }   // 函数指针作参数

i64 main() {
    fn(i64) -> i64 f = dbl;    // 显式类型
    var g = inc;               // 由初始化器推断为 fn(i64)->i64
    i64 a = f(3);              // 间接调用 -> 6
    i64 b = g(10);             // -> 11
    i64 c = apply(dbl, 5);     // 把函数当值传参 -> 10
    f = inc;                   // 可重新赋值
    if (f == inc) { a = a + 1; }   // 函数指针比较
    return a + b + c;
}
```

- 支持：函数名作值、间接调用、作形参、存入结构体字段（含结构体数组）、重新赋值、比较。
- **成员调用语法** `o.apply(5)`（Batch 79）：直接调用结构体字段里存的函数值，支持嵌套链 `o.inner.f(5)` 与多参数函数：

  ```vatr
  struct Ops { fn(i64) -> i64 apply; }
  i64 dbl(i64 x) { return x + x; }
  i64 main() { Ops o; o.apply = dbl; return o.apply(5); }   // -> 10
  ```
- 后端：**C** 与 **x86** 均支持；**VM 后端不支持**函数值/间接调用/成员调用，会在编译期给出清晰错误（`compile with --target=c or x86`）。
- 调用空函数指针（`fn(...) f = 0; f(x);`）是未定义行为（C/x86 会段错误），不做运行时检查。

### 短路求值（`&&` / `||`）

`&&`、`||` 三后端（native / C / VM）均为**真短路**：左侧已决定结果时右侧不求值，结果归一化为严格 `0`/`1`（如 `42 && 7 == 1`、`0 || 42 == 1`）。因此 `p != 0 && p[0] == 1` 在 `p` 为空时是安全的（右侧不执行）。

## 并行计算（Batch 80-81）

`stdlib/parallel.vatr`（依赖 `stdlib/thread.vatr` 的 pthread 封装）提供 `parallel_for(threads, arr, n, f)`：把 `arr[0..n)` 静态连续分片给 `threads` 个线程（≤8），每线程对区间元素施加 `f`（`fn(i64)->i64`，写回 `arr`）。仅 **native / C**（pthreads）；VM 后端不支持。

```vatr
use "../../stdlib/parallel.vatr";
i64 dbl(i64 x) { return x + x; }
i64 main() {
    i64 n = 1000; i64* a = malloc(n * 8);
    i64 i = 0; while (i < n) { a[i] = i; i = i + 1; }
    parallel_for(4, a, n, dbl);
    return serial_sum(a, n) == 999000 ? 0 : 1;
}
```

**性能（2 核机器，`scripts/bench81.sh`，CPU 密集，5 次中位）**：

| N | 串行 | p1 | p2 | p4 |
|---|---|---|---|---|
| 10000 | 44ms | 39ms | 20ms (2.20x) | 20ms (2.20x) |
| 100000 | 389ms | 378ms | 191ms (2.04x) | 191ms (2.04x) |
| 1000000 | 3772ms | 3781ms | 1901ms (1.98x) | 1909ms (1.98x) |

2 线程接近 2 核线性加速（~2x）；4/8 线程受限于 2 物理核，封顶在 ~2x。

**并行 SHA-256d 挖矿示例**（`examples/parallel_sha256d.vatr`，用法 `<s|p> <threads> <n>`）：每个 nonce 构造 64 字节块，算 SHA-256d，把摘要首字写入 `arr`；退出码为 `(校验和 + 7×命中数)&255`，串行/并行一致。N=100000 串行 51ms → 2 线程 26ms（1.96x）。`examples/parallel_sha256d.c` 是等价的 C 参考实现，交叉校验退出码一致（如 n=4000 均为 177）。

**与 C 对比（软件 SHA-256d，N=200000，5 次中位，均 -O3）**：C 串行 101ms / p2 53ms；Vatric x86 串行 396ms / p2 219ms（约为 C 的 4.1x，双方都 ~2x 并行加速）。

**SHA-NI 变体**（`examples/parallel_sha256d_shani.vatr`：`sha256rnds2` 轮 + `sha256msg1/2` 向量化消息扩展；线程安全：全局 K 只读、W 与 SHA-NI 状态为每次调用的局部变量）。N=100000，p2，2 核，5 次中位，均 -O3：

| 版本 | 耗时 |
|---|---|
| Vatric 软件 SHA | 102ms |
| Vatric SHA-NI | 68ms（比自身软件版快 ~1.5x） |
| C 软件 SHA -O3 | 27ms |
| C SHA-NI（朴素参考） | 426ms |

四方校验和一致（n=4000 均为 177，串行==并行）。**如实结论**：SHA-NI 让 Vatric 提速 ~1.5x，但完整 SHA-256d 仍约 2.5x 慢于 C -O3 标量；此处的 C SHA-NI 是朴素参考实现（标量消息扩展 + extract 解包），未经调优，不代表 OpenSSL 级 C。Batch 55 的「SHA-NI 领先 C」是单块压缩微基准，不适用于完整 SHA-256d 流水线。

**挖矿示例**（`examples/miner_demo.vatr`，端到端：args + parallel_for + SHA-NI）：

```
$ ./miner_demo --threads=2 --nonce-count=10000
threads=2 total=10000 found=45 checksum=21408186748860
```

**Vatric 差异化定位（实测）**：多核并行与 C 持平（都 ~2x/2 核）；硬件原语路径（SHA-NI）让 Vatric 相对自身软件版提速 ~1.5x；但完整密码学流水线仍慢于优化 C（缺 GPR 全局寄存器分配）。普通标量负载追平 C 是当前目标。

**限制**：≤8 线程、静态分片（负载不均时会有拖尾）、仅 native/C、VM 不支持。`[byte;N]` 小元素数组在 C 后端不支持、x86 上不可靠——哈希等按 `u32` 字处理（见示例）。本机仅 2 物理核，4+ 核扩展性需在更大机器验证。

## GPU 支持（骨架）

`--emit-cuda` 识别顶层 `kernel` 定义，不做 LLVM IR 代码生成，而是：

1. 生成一个 `.cu` 文件，内含对应的 `__global__` 函数，把 `parallel_for` 映射为 CUDA 线程索引：
   `int i = blockIdx.x * blockDim.x + threadIdx.x;` 配合边界检查 `if (i < n)`。
2. 生成 host 端 C 调用骨架：`cudaMalloc`、`cudaMemcpy(H2D)`、`<<<grid, block>>>` 启动、
   `cudaDeviceSynchronize`、`cudaMemcpy(D2H)`、`cudaFree`。

当前仅做**代码生成骨架**，不负责运行时的 GPU 调度优化，也不依赖本机 GPU（测试环境无 GPU 时只需校验生成的代码语法）。

示例：

```
public kernel vec_add(float* a, float* b, int n) {
    parallel_for i in 0..n { b[i] = a[i] * 2.0; }
}
```

## VM 后端（第二后端：字节码解释器）

`--backend=vm` 不调用 LLVM，而是把类型检查后的程序编译为 Vatric 字节码（VBC），输出 `.vatbc` 文件。
`vatrvm` 是一个独立解释器，加载 `.vatbc` 并执行，`main` 的返回值即进程退出码。

```
vatricc prog.vatr --backend=vm -o prog.vatbc   # 编译为字节码
vatrvm prog.vatbc                               # 解释执行
vatrvm --trace prog.vatbc                       # 逐指令打印 [PC: 0xXXXX] Opcode: MUL, SP: 12
```

- 64 位栈机：值栈 65536 槽、调用深度上限 1024。
- 指令：算术/比较（有符号/无符号/浮点双 opcode）、`LOAD/STORE/DUP/POP`、`JMP/JZ/JNZ`、`CALL/RET/RETV`、字面量 `PUSH_I64/PUSH_U64/PUSH_F64/PUSH_STR`、指针 `ADDR/DEREF/STOREF`、`CALL_NATIVE`、枚举 `NEW_ENUM/GET_TAG/GET_PAYLOAD`。
- 字节码格式版本 **2**：`LOAD/STORE/ADDR` 的局部槽号操作数从 u8 扩为 **u16**（little-endian），使一个函数可寻址 >255 个局部槽（例如 `[i64;256]` 局部数组之后再声明局部变量，后者落在槽 256+）。`.vatbc` 头部版本字节为 2；旧版（版本 1）`.vatbc` 会被 `vatrvm` 拒绝（`VM: unsupported version 1`），需重新编译。`ctx_lookup` 的“未找到”哨兵也从 255 改为 `0xFFFFFFFF`（u16 槽下 255 已是合法槽号）。
- 支持：数值/字符串字面量、`let/var/const`、`if/else`、`while`、`for`（编译期转为 `if`+`JMP`）、函数调用（含递归）、整数/浮点算术与比较、**取模 `%`**、指针解引用/取址、**局部数组 `[elem; N]`（8 字节元素：i64/u64/指针）**、FFI（`puts`/`malloc`/`free`/`__vatr_print`）、带载荷枚举与模式匹配。
- **struct 按值（已实现）**：`return <struct>`、`f(<struct> arg)`、`a = b`（整 struct 拷贝）均按 `size_of_type` 逐槽拷贝。结构体 rvalue 用地址模型（求值为其连续槽的地址）；按值**返回**时在堆上 `malloc` 一份副本并返回其指针（保证嵌套调用不覆盖外层正在构建的返回值），该副本**不回收**（VM 无 GC，运行期常驻）。验收：`struct_byval`、`sret6` 三后端一致（VM/C/x86）。
- 暂不支持：**窄元素数组（`i32`/`byte` 元素——VM 的 8 字节槽无法与 C 的紧凑布局一致，编译期报 `small-element arrays not supported yet`）**、struct 数组/嵌套 struct 按值、`parallel_for/spawn/sync`、GPU kernel —— 编译期报 `VM backend not supported yet`。
- 运行时安全：除 0、栈溢出、调用深度超限、非法 Opcode、越界跳转、指针越界/悬垂解引用、**局部数组索引越界**均打印 `VM Runtime Error` 并退出，绝不触发宿主机 SEGV。数组越界由 `VBC_OP_BOUNDS_CHECK`(0x40) 在 VM 层精准拦截，报 `array index out of bounds (idx=X, size=Y)`（size 从编译期类型串 `[elem; N]` 得知，仅 VM 后端、仅定长局部数组；C 后端保持原生语义）。
- 与 LLVM 后端一致性：同一程序在两个后端的退出码一致（e2e 校验）。
- FFI 限制：VM 后端的 FFI 仅支持内建注册的 C 函数（如 `puts`、`malloc`、`free`），暂不支持动态链接库（`dlopen`/`dlsym`）。

## 自举代码生成器（Vatric 写 Vatric 的后端）

`std/codegen/` 用**纯 Vatric** 实现了一个 Vatric→VBC 代码生成器，打通完整自举闭环：

```
Vatric 源码 -> Lexer -> Parser (AST) -> Codegen (VBC) -> test.vatbc -> vatrvm
```

- `std/lexer/lexer.vatr`：词法分析器（标准库模块，含 `==`/`!=`/`<`/`<=`/`>`/`>=` 与行号）。
- `std/parser/ast.vatr` + `std/parser/parser.vatr`：AST 定义 + 递归下降解析器（优先级攀登、括号、函数声明、`if`/`else`/`while`、赋值、错误恢复）。
- `std/codegen/codegen.vatr`：把 AST 翻译成 VBC 字节码。`VecU8` 字节缓冲、`emit_u8/u32/u64/i64` 发射原语、后序遍历（先左后右再运算符）、以及**跳转回填**（`VecPatch` 记录占位符位置，`patch_le32` 回填相对偏移 `target - (patch_pos + 3)`，因为 VM 执行 `pc += off` 时 `pc` 指向 opcode）。
- `std/codegen/main.vatr`：驱动——对源串 lexer→parser→codegen→组装 `.vatbc`→`fwrite`（校验写入字节数）。
- **多函数**：`compile_program` 两遍扫描——Pass 1 注册所有函数名→索引（前向引用可解析），Pass 2 把每个函数体发射进**同一个共享 code blob**（相对跳转偏移不受函数数量影响）。`CALL func_idx` 从左到右压入实参（VM `base = sp - n_params`，arg0 → 局部槽 0）；函数表 `name→idx` 由 `Ctx` 共享。
- **break/continue**：`Ctx` 内建 loop 栈，进入 `while` 压帧，`break`/`continue` 把跳转占位符记入当前帧，`while` 结束统一回填到 `end`/`cond`。

自举中发现并修复的真实编译器 bug：
- **枚举作 struct 字段尺寸为 0**：枚举布局在 struct 布局之后才算，导致 `struct Token { TokenKind kind; }` 字段重叠。修复：枚举注册 + 布局提前到 struct 布局之前。
- **自引用枚举无法解析自身类型**：`Expr::Binary(Expr*, ...)` 解析变体载荷时 `Expr` 尚未进类型表。修复：先预留所有枚举名 + self_type，再算布局。
- **类型表增长丢失已注册类型**：`get_struct_entry`/`get_enum_entry` 用 `vatr_arena_calloc`（bump 分配，增长不拷贝旧内容），一旦超过初始容量，之前注册的 struct/enum 及其缓存 LLVM 命名类型全部丢失，后续查找重复 `LLVMStructCreateNamed` 产生编号重复类型，LLVM 校验失败。修复：增长时把旧条目拷贝到新块。
- **跳转回填基址 off-by-one（C VM 后端 + Vatric codegen 都有）**：VM 计算 `t = pc + 4 + off`（`pc` 指向 opcode），回填基址应为 `操作数位置 + 3`。C 版 `vatr_bc.c` 的 break/continue 与 Vatric codegen 最初都用 `+ 4`，导致所有 if/while/break 跳转提前一字节（`illegal opcode 0xFF`、结果错误）。随机多特性探针程序暴露了 C VM 后端的这处；两处均已修复。

## 自举尝试（任务 16：让 Vatric 编译器编译自己）

搭建了真正的自举闭环骨架，并诚实地记录了当前的能力边界。

**已打通的部分**：
- `std/compiler/main.vatr`：**母体编译器驱动**——`use` 进 Lexer/AST/Parser/Codegen，读 `VATR_IN` 文件、经纯 Vatric 管线编译、写 `VATR_OUT`。用 C 版 `vatricc` 编译它得到 `vatc_vatr`（一个能读 .vatr 输出 .vatbc 的本地编译器）。验证：`return 42` → exit 42，`add(1, 2*3)` → exit 7。
- `std/compiler/selfhost_merge.py`：**物理合并脚本**——把 memory+lexer+ast+parser+codegen+driver 按依赖序展平成单文件 `std/compiler/selfhost.vatr`（剥离 `use`、去掉 `mem::`/`lx::`/`ast::`/`ps::`/`cg::` 前缀）。跨模块符号普查显示六个模块函数/struct/enum 命名全不冲突，无需重命名。C 版 `vatricc` 能干净编译展平后的 `selfhost.vatr`。
- **惊险一跃**：`vatc_vatr` 编译 `selfhost.vatr`（它自己的展平源码）——已能运行不崩溃。

**发现的能力边界（诚实记录）**：
纯 Vatric 编译器（lexer+parser+codegen）目前只支持**子集**——普通函数 + `var`/`return`/`if`/`else`/`while`/`break`/`continue` + 赋值 + 函数调用 + 算术/比较。而编译器**自身的源码**恰恰是用 struct、enum（带载荷）、`match`、`extern`、指针与成员访问（`a->field`）写的。因此当它解析自己的源码时，这些结构会被解析器**静默丢弃**，`selfhost.vatr`（56KB、130+ 函数）编译后只剩 30 字节的空 `.vatbc`（0 个函数存活）。**真正的自举**需要纯 Vatric 编译器支持 struct/enum/match/extern/指针/成员访问——相当于把 C 版 `vatricc` 的整个前端 + 类型检查 + struct/enum 代码生成用 Vatric 重写，规模是任务 11–15 的数倍。

**顺带修复的真实健壮性 bug**（解析器在遇到不支持的构造时崩溃而非优雅报错）：
- **固定容量函数数组溢出**：`parse_program` 用固定 `body_cap()`（64）槽位的 `funcs` 数组，超过即写越界。修复：按 token 数（函数数的上界）分配。
- **恢复死循环 → SIGSEGV**：解析到 `struct`/`enum`/`match`/`extern` 等不支持构造时，panic 恢复 `p_synchronize` 遇 `}` 不前进，`parse_program` 循环卡死并越界写 → 段错误。修复：恢复后若位置未前进则强制 `p_advance`，并以 `fd != 0` 判定成功（原先用粘滞的 `p->failed` 标志，会误丢弃后续成功解析的函数）。现在编译器遇到不支持的构造能优雅跳过而非崩溃。

### 自举子集 Demo（任务 16 步骤 1：已跑通）

在通往完全自举的路上，先证明了**纯 Vatric 编译器确实能编译非平凡程序**。`tests/fixtures/selfhost_demo.vatr` 是一个完全不用指针/struct/enum 的程序：多函数（`is_prime`/`count_primes`/`collatz_len`/`fib`/`gcd`/`main`）、`while`、`if`/`else`、递归（`gcd`）、减法模拟取模（`a - (a/b)*b`）、下划线标识符。完整管线：

```
C vatricc -> vatc_vatr (Vatric 编译器)
vatc_vatr -> selfhost_demo.vatr -> demo.vatbc
vatrvm    -> demo.vatbc -> exit 202   (count_primes(50)+collatz_len(27)+fib(10)+gcd(1071,462) = 15+111+55+21)
```

`ctest -R selfhost_demo` 把这条管线做成回归测试。为了让 demo 跑通，**又发现并修复了两个纯 Vatric 词法分析器的真实 bug**（两者都是自举的硬阻塞，因为编译器自身源码大量使用）：
- **标识符不支持下划线**：`is_alpha` 只认 `a-z`/`A-Z`，`scan_alnum` 只认字母+数字，导致 `is_prime` 被切成 `is`+`_`+`prime`，解析直接崩。修复：`scan_alnum` 与词首判断都接受 `_`（标识符 = 字母/下划线开头，后接字母/数字/下划线）。
- **不支持注释**：`lex` 完全没有注释跳过逻辑，源文件里的 `/* ... */` 和 `//` 会被当成 token，带注释头的文件解析成 0 个函数。修复：在 `lex` 主循环加入注释跳过——支持**嵌套块注释**（与 C 版一致，`/* /* */ */`）和行注释 `//`，并正确累计行号。

这两处 + 前面的解析器健壮性修复，都是自举路上「用 Vatric 编译器处理真实 Vatric 源码」时暴露的真实缺陷。

### 指针 / 堆层（任务 16 步骤 2：进行中）

向编译 `memory.vatr`（Arena 分配器）推进的指针/堆层扩展。分两块落地，都已跑通并做成 `selfhost_demo` 回归测试：

**2a. ADDR / DEREF / STOREF（取址 / 解引用读 / 解引用写）**——已跑通：
- 词法：新增 `&`（AMP）token（`*` 已有）。
- AST：`Expr::AddrOf`、`Expr::Deref`、`Stmt::DerefAssign`。
- 解析：前缀 `&`/`*` 在 `parse_primary` 绑定最紧（`*p + 1` 解析为 `(*p)+1`）；`*p = v;` 解析为 DerefAssign。
- 代码生成：`ADDR slot`（`&var`）、`DEREF size`（`*p` 读）、`STOREF size`（`*p = v` 写），全部 8 字节（`ptr_size()`）。
- 验证：`var x=5; var p=&x; *p=7; return *p;` → exit 7；只读解引用、解引用赋值算术、双重解引用均正确。

**2b. struct + 成员访问 + malloc**——已跑通：
- 词法：新增 `->`（ARROW）token。
- AST：`Expr::Member(base, field)`、`Stmt::MemberAssign(base, field, value)`、`StructDef`/`FieldDef`，`Program` 增加 `structs`/`nstructs`。
- 解析：`parse_struct` 解析 `struct Name { type field; ... }`；`parse_primary` 加 `->field` 后缀（可链式 `a->b->c`）；`base->field = v;` 解析为 MemberAssign。
- 代码生成：共享**字段偏移表**（字段名 → 字节偏移，`compile_program` 从 struct 定义一次性构建，跨函数共享）；`base->field` = `base + offset` 再 `DEREF`；`base->field = v` = 地址 `base+offset` + `STOREF`；`malloc`/`free` 通过 VM 原生注册表 `CALL_NATIVE`（malloc=2, free=3）。
- 验证：`struct Point{i64 x;i64 y}` + `malloc` + `p->x=3;p->y=4;return p->x+p->y;` → exit 7；复杂场景（成员读写、`o->a=o->a+o->b`）→ exit 50。

### 子任务 A：Scope Stack 符号表（已跑通）

为精确类型查找（`base->field`）和指针步长打基础，把 codegen 符号表从扁平「名字→slot」重构为**作用域栈**：
- `Ctx` 增加 `types[]`（每 slot 的声明类型）、`max_locals`（高水位，因为作用域弹出会截断 `nlocals`）、作用域栈（`scope_starts[]` + `scope_depth`）。
- `ctx_declare(name, ty)` 记录名字 + 声明类型；`ctx_lookup` **从高到低**查找（内层优先），正确处理**变量遮蔽**；`ctx_scope_push/pop` 进入/退出作用域（弹出截断 `nlocals`，被遮蔽的外层名字重新可见）。
- `emit_block` 围绕块体压/弹作用域；函数参数在函数最外层作用域声明（带 `Param.ty` 类型）。
- 验证：while 内遮蔽（外层 `x=1` 在内层 `x=5` 作用域结束后还原，`y=5`，返回 6）；if 内遮蔽（返回 1）；嵌套遮蔽（返回 1）；指针程序经作用域栈仍正确（返回 9）。

### 子任务 B：指针算术 `p[i]` / `&p[i]` / `p[i]=v`（已跑通）

带**类型步长**的指针索引，向 memory.vatr 的 `&a->blocks[i]`/`cur->data[j]` 推进：
- 词法：新增 `[`/`]`（LBRACKET/RBRACKET）。
- AST：`Expr::Index(base, index)`、`Stmt::IndexStore(base, index, value)`；`make_type_name` 构造 `T`/`T*` 类型串；`parse_struct`/`parse_func` 现在记录完整类型名（`i64*` 等指针类型）。
- 解析：`[index]` 后缀（可链式 `a->blocks[i]`）；`expr[index] = value` 解析为 IndexStore；`&base[index]` 在 AddrOf 分支处理。
- 代码生成：struct 尺寸表 + `size_of_type`/`elem_stride`/`stride_of_expr`；`base[idx]` = `base + idx*步长` 再 `DEREF`；`&base[idx]` 只算地址不 DEREF；`base[idx]=v` = 地址 + `STOREF`。步长按基类型推导——`byte*` 步长 1，`struct*` 步长为 struct 尺寸。
- 验证：`i64*` 数组 `p[i]` 读写求和（exit 90）；类型化 `struct*` 数组 `&arr[i]` + `q->x`（步长 16，exit 13）。

### 关键发现：memory.vatr 的真正门槛（已突破）

诚实评估后：**memory.vatr 不用 enum/match**（0 次），所以原定的「子任务 C（VM enum/match）」对编译它并非必需。它真正的门槛是——**memory.vatr 用 C 式类型化 Vatric 写成**（`byte* arena_alloc(Arena* a, u64 n)`、`BlockMeta* cur = ...`、`u64 needed = ...`），而 Vatric 解析器原先只认 `func`/`var` 玩具子集。

**这个门槛已突破**——解析器现在接受：
- **C 式函数定义**：`RetType name(params) { body }`（显式返回类型，无 `func` 关键字）。`parse_func` 重构出共享的 `parse_func_tail`（参数+函数体），玩具形式 `parse_func` 和新 `parse_cfunc` 复用；`parse_program` 用 `IDENT IDENT '('` 识别 C 式形式。
- **类型化局部声明**：`Type name = expr;` / `Type* name = expr;` / `Type name;`（无初始化），用 `IDENT [STAR] IDENT ('='|';')` 前瞻识别。
- **点成员访问**：`.`（DOT）与 `->`（ARROW）并列，支持 `base.field` 和 `base.field = value`（值 struct 如 `Arena a; a.count = 0`）。

**结果**：memory.vatr 现在编译到 **133 字节** `.vatbc`（从 30 字节/0 函数大幅提升）——它的函数首次在解析后存活。

### memory.vatr 经 C-Target 编译，Arena 真正能工作（Phase 2 里程碑）

**memory.vatr 经 C-Target 路径（`VATR_TARGET=c`）编译成合法 C，且 Arena 分配器真正能工作**。为让三个函数（arena_new/arena_alloc/arena_free）全部发射，修复了多个真实缺陷：
- **C 式函数检测支持指针返回类型**：`BlockMeta* probe(...)` 是 `IDENT '*' IDENT '('`，原先只认 `IDENT IDENT '('` 导致 arena_alloc/arena_free 被丢弃。
- **混合后缀**：`a->blocks[i].data`（成员→索引→成员）原先因两个独立后缀循环而丢尾部 `.data`，现合并为单循环处理 `->`/`.`/`[idx]` 任意顺序。
- **成员访问记录 `.`/`->`**：Member/MemberAssign 记录 is_dot，C 发射器据此选 `.` 还是 `->`。
- **VarDecl 记录声明类型**：C 式类型化声明记录类型，C 发射器发射声明类型（`struct Arena a;`），支持无初始化形式。
- **C 发射器补全**：out_ctype 映射 byte/u8/i32/i64/u64、struct 加 `struct` 关键字、处理指针类型和 void；emit_c_expr/emit_c_stmt 补 AddrOf/Deref/Member/Index/MemberAssign/DerefAssign/IndexStore。

**验证**：memory.vatr 经 C-Target → memory.c（gcc -Wall 零警告零错误，3 个函数）→ 链接测试程序 → Arena 分配内存、读写正确（PASS）。

**发现的语言语义问题**：Vatric 的 `&&` **不短路**——`if (target != 0 && streq_lit(target, "c"))` 在 VATR_TARGET 未设时以 target==0 调用 streq_lit，解引用 NULL → 段错误。已用嵌套 if 规避。这是需要重访的根本语义缺口。

**剩余**：memory.vatr 在 VM 路径仍受限（struct 按值返回、整 struct 拷贝）。（注：struct 按值返回/参数/整拷贝已在 Batch 28.5 补齐，见 VM 支持说明；副本不回收。）C-Target 路径是 Stage 1/2 自举接力的路线。

### Batch 8.0 + 9.x：自举编译器的局部数组与取模（三阶段后端打通）

给**自举编译器**（`std/`，纯 Vatric）补齐了两块写真实算法（哈希表、S-Box、环形缓冲）必需的基础设施，分阶段在 Parser → Cemit(C 后端) → Codegen(VM 后端) 三层逐一打通，每阶段跑定点自举守护 `scripts/test_bootstrap.sh`。

- **局部数组 `[elem; N] name;`**（三阶段）：
  - Parser（`std/parser/parser.vatr`）：`parse_array_decl` 解析 `[elem; size]`，把 size 用**除法乘法恒等式**（`digit = (n/p10) - (n/(p10*10))*10`，因当时无 `%`）编码进类型串 `"[elem; N]"`，支持多位数（`[i64; 1024]`）。
  - Cemit（`std/cemit/cemit.vatr`）：`emit_array_vardecl` 发射 C 原生数组 `elem_ctype name[N];`（`[N]` 必须在 name 后，不能走 `out_ctype`）；索引 `a[i]` 复用已有 `Index -> base[idx]`。
  - Codegen（`std/codegen/codegen.vatr`）：数组占 `N` 个连续 8 字节槽；索引 = `ADDR base_slot + i*8` + `STOREF/DEREF`（复用指针索引机制）。
  - **stride 决策——限死 8 字节元素**：VM 值栈是 8 字节定长槽，`i64/u64/指针` 数组的步长与 C 原生布局比特级一致；`i32/byte` 等窄元素在 C 紧凑排列、在 VM 占整槽，会静默错配，故 **C 后端与 VM 后端一致编译期拒绝**（`small-element arrays not supported yet`），等未来加内存对齐再放行。**注意三后端不一致（已知，Batch 28.5 待办）**：原生 x86 后端其实**支持** `[byte; N]`（可 emit 字节数组 + `movzx` 变址查表，实测 `[byte;256]` 原生正确、C/VM 报 `small-element arrays not supported`），因此含窄元素数组的程序只能在原生后端编译。作为 **Batch 28.5 待办**：给 C/VM 补窄元素数组支持，恢复三后端一致（收益主要是缓存足迹，指令数不变，排在寄存器分配之后）。
  - **极限验收**：`enum Op{...}` + `[i64; 3] table` + `table[Op::SUB as i64]` 索引，VM 与 C 后端**都返回 20**；1024 元素最高索引、u64 元素、单函数多数组全通过。
- **取模 `%`**（Batch 9.1，全层）：此前 Vatric 词法器无 `%` token、BinOp 无 `OP_REM`，源码里任何 `%` 都产生非法 token（曾迫使 digit 提取用除法恒等式绕过）。现补齐：lexer `PERCENT` → ast `OP_MOD` → parser 优先级 8（与 `*`/`/` 同级、左结合）→ cemit 发射 C 原生 `%` → codegen `op_mod()=0x0F=VBC_OP_IMOD`（C VM 早已 dispatch IMOD，`(int64_t)a % (int64_t)b` 与 C 的 `%` 比特级一致，含负数截断语义）。
- **顺带修掉两个真实 bug**：
  - **`ctx_declare` 堆溢出**：name/type 缓冲只在 `nlocals == cap`(初始 64) 时扩容，但数组/结构体一次写 `nslots` 个保留槽，超过 64 的聚合（如 100 元素数组）写越界破坏堆 → 类型指针损坏 → 数组静默退化。改为按 `nlocals + nslots` 预留容量。这是隐藏的定时炸弹（结构体也能踩）。
  - **数组 VarDecl 幽灵 store**：数组声明无初始化器，但 VarDecl 无条件发射 `store slot`，弹出一个从未 push 的值，**破坏操作数栈**——数组声明在索引变量之前时，后续局部读取全错，`table[idx]` 算出越界地址。改为仅 `init != 0` 才 store（帧建立时已清零）。

**验证**：`17%5=2`、优先级（`10%3*2 + 2 + 10%3 + 100%7%3 = 7`）、负数取模（`0-7%3 = -1`，两后端一致退出 255）、哈希表模式（`t[12345%16]`）在 VM 与 C 后端一致；定点自举 INTACT；CTest 5/5。

- **`for` 循环**（Batch 9.3，糖化/desugar）：`for (init; cond; step) body` 在 parser 内糖化为 `init; while (cond) { body; step; }`，包装成 `BlockStmt`（init 与 while 作为单条语句返回，且 init 有独立作用域）。codegen/cemit 仅加一个 `BlockStmt` 透传 case（复用 `emit_block`/发射 C 块），**无任何新循环逻辑**——循环就是普通 `WhileStmt`。修复了此前 `for` 被**静默吞成畸形字节码**（30 字节空 .vatbc、exit 0）的问题，现在语法错误走 `p_error` 明确报错。**`continue` 在 for 体内被拒绝**（糖化后 continue 会绑定到 while、跳过 step），报 `'continue' inside 'for' is not supported yet`；而嵌套 while 内的 continue 仍正确绑定到内层 while。求和 1..100=5050，两后端 exit 186。

- **VM 越界 Trap**（Batch 10）：`VBC_OP_BOUNDS_CHECK`(0x40)。codegen 在发射 `table[idx]` 时，若 base 是**定长局部数组**（size 从类型串 `[elem; N]` 得知），在 idx 压栈后、`stride/MUL/ADD` 前插入 `BOUNDS_CHECK size`。VM 弹出 idx、读 size 立即数，`idx<0 || idx>=size` 则 `VM_FAIL("array index out of bounds (idx=X, size=Y)")` 精准报错退出，否则把 idx 压回供后续使用。指针 base 无编译期 size，不加检查（同 C）。C 后端保持原生语义不加 trap（按用户决策，VM-only 沙箱）。验收：`a[3]`/`idx=-1` 精准报 `(idx=3,size=3)`/`(idx=-1,size=3)`，正常访问不受影响，S-Box 模式（for+取模+数组）跑通。

- **堆内存分配 malloc/free**（Batch 11）：解锁 RandomX 级别的堆外大内存（栈上定长数组会爆栈）。侦查发现 **VM 早已内置 malloc/free natives（id 2/3）且带精确区域注册**——`native_malloc` 用真实 size `reg_add` 注册每块，每次 `DEREF/STOREF` 经 `reg_contains` 校验，所以堆指针的越界保护（野指针 trap 而非段错误）早已存在。核心修复：`IndexStore`/索引读原先用硬编码 `ptr_size()=8` 发射 `STOREF/DEREF`，对 `byte*`（1 字节元素）既写错宽度又溢出块的注册边界（`buf[1023]` 于 1024 块：1023+8=1031>1024→trap）。改为发射**元素尺寸**（`low8(stride)`，byte*→1、i64*→8），byte* 索引打通且区域检查变精确。C 后端补 `extern void* malloc(unsigned long);`/`extern void free(void*);` 原型（否则 gcc 隐式 `int malloc()` 截断 64 位指针）。**动态指针越界检查依赖已有的区域注册**（按块精确、零开销），不加 Header 元数据（留作未来加固）。验收：`byte* buf=malloc(1024)` 读写首尾→42、`i64* arr=malloc(800); arr[99]`→123、`malloc(10); buf[10]`→精准越界 trap（size 1）、`malloc(10MB)` 读写→24，VM/C 一致。

- **原生按位或 `|` 与异或 `^` + C 对齐优先级**（Batch 13.1，commit `d328215`）：RandomX 以 XOR 为命脉（寄存器混合、scratchpad 混淆、最终折叠），`|`/`^` 必须是一等公民。照 `%` 的七点模式补齐：lexer 加 PIPE/CARET（`||`→OROR 的双字符前瞻早已在单字符 fallthrough 之前，故加单 `|`→PIPE 不会拆散 `||`）、AST 加 OP_BITXOR/OP_BITOR、codegen 加 opcode 0x36/0x37、vatr_bc.h 加 VBC_OP_IXOR/IOR、vatrvm.c 加执行分支、cemit 透传 `^`/`|`（顺带补上原先缺失的 `<<`/`>>` 符号）。**借此把优先级表彻底理顺成 C 标准**（原表 `==` 比 `&` 绑定更松，是错的）：`||` < `&&` < `|` < `^` < `&` < `==` < 关系 < 移位 < 加减 < 乘除模（1..10），token 级 `tok_prec` 与 AST 级 `prec_of` 同步。验收：`12|10`=14、`12^10`=6、`a&b|c^d`=13（证 `&`>`^`>`|`）、`a&b==10`=0（证 `==`>`&`），双端一致。
- **修复语句 store 的栈泄漏**（commit `876875c`）：RandomX 的 1MB scratchpad 初始化循环（`spb[i]=...` 100 万次）在 VM 上爆栈（VM_STACK_CAP=65536，约 6.5 万次即溢出）。定位：泄漏随**迭代次数**增长、只发生在 store 循环。根因是两套赋值模型的契约错配——VM 的 `STOREF` 弹出 (addr,value) 后会**回推 value**（"赋值表达式产生被存值"，net −1），这对 **C 参考编译器**（`src/ir/vatr_bc.c` 把赋值 lowering 成表达式 `x=(b[i]=v)`，回推值被外层表达式消费）是正确的；但**自举编译器**把赋值 lowering 成**语句**（Vatric 无赋值表达式），语句 store 期望 STOREF 清空栈，却被留下一个值→每次泄漏 1 槽。少数 store 无害（泄漏值不被读、RET 取栈顶），循环里致命。修复：保留 STOREF 的 yield（不动 VM 与 C 参考表达式模型，test_e2e 不受影响），让自举的三个语句 store（IndexStore/DerefAssign/MemberAssign）在 STOREF 后补 `POP` 消费掉 yield，栈变平衡。
- **RandomX 级挖矿终极压测**（Batch 13.2）：纯 Vatric 写的忠实挖矿执行逻辑，双后端校验和**完全一致**。① 1MB scratchpad（`byte* spb=malloc(1048576)`，byte 视图 + xorshift64 伪随机填充）；② `struct RegState { i64 r0; i64 r1; i64 r2; i64 r3; }` 寄存器组；③ 1000 次混合循环（scratchpad 64 位字读写 + `^`/`|`/`&`/`<<`/`>>`/旋转/`%`/`+`，地址用掩码 `& 131071` 保证不越界）；④ XOR 折叠校验和。VM 与 C 后端均返回 **76**，5 次运行确定，0.1 秒。标志着 Vatric 已能编写真实 RandomX 风格的内存硬挖矿内核。

## Batch 14：通用语言基建补齐

Vatric 是通用系统级语言（挖矿只是目标应用之一），优先补齐缺失的通用语法。

- **for 循环里的 continue**（Batch 14.1，commit `929f0e6`）：9.3 曾因糖化坑禁用它——`for` 糖化为 `while` 后 step 追加在体末，普通 `continue` 跳到条件会**跳过 step**。改为**改写体**：新增 `Stmt::ForContinue(step)` 携带 step；`for_rewrite_continue`（镜像 `for_body_has_continue` 的遍历——穿过 if/block 但不下钻嵌套循环）把绑定到 for 的 `ContinueStmt` 就地替换为 `ForContinue(step)`。Codegen 发射 step 后再 JMP 到循环头（复用 cont_sites 回填）；Cemit 发射 step 后 `continue;`。step 在字节码里出现两次（continue 路径 + 落空路径），是代码重复非 bug。验收：奇数和 25、嵌套 if 里 continue 23、while-continue 回归 25，双端一致无死循环。
- **全局变量**（Batch 14.2，commit `1ae683b`）：系统语言的命脉。原先 `Program` 只有 funcs/structs/enums，顶层 `i64 G = 42;` 被静默丢弃，引用它双后端都失败。贯穿全管线补齐：① AST 加 `GlobalVar{name,ty,init}` + `Program.globals`；② Parser 顶层识别 `Type Name = init;`（用 `=`/`;` 与 C 风格函数的 `(` 区分）；③ Codegen 共享全局表（名→全局段索引）+ 新 opcode `GLOAD(0x38)`/`GSTORE(0x39)`，Var 读/Assign 写在非局部时发射全局存取（局部优先，可遮蔽全局）；④ 全局初始化作为 **main 开头的 prologue**（在 `off=code->len` 之后发射，使入口 PC 指向它）；⑤ VM 分配 256 项零填充全局段（`calloc`，整个程序运行期存活、独立于任何帧）；⑥ Cemit 在文件顶层（enum/struct 之后、函数之前）发射 `int64_t G = init;`（C 原生静态存储）。验收：单全局 42、多全局+跨函数+无初始化（total 累加）128，局部遮蔽全局，全部既有特性回归通过。

至此 Vatric 补齐了 for-continue、全局变量两大通用基建，加上既有的 struct/数组/指针/堆/位运算/控制流，已能编写任意类型的系统软件。

- **match 的 VM 后端**（Batch 14.3，commit `885c6e8`）：`match` 原先只有 C 后端（cemit lowers 成 C switch），VM codegen 里 MatchStmt 出现 0 次。补齐为**指令级比较链**（最通用）：求值 scrutinee 一次（payload-less 枚举的值就是 tag），每个具名分支 `DUP + PUSH tag + EQ + JZ 下一分支`；`_` 通配分支无条件执行；每分支末尾隐式 break + 显式 `break` 都经循环 break 机制（brk_sites）回填到 match 末尾（break 退出 match）；scrutinee 每次比较 DUP、末尾统一 POP（matched/break/无匹配三条路都到达末尾，栈平衡）。**踩坑**：`jz_pos` 误在 `emit_u8(op_jz())` 之前取值→`patch_le32` 覆盖了 JZ 操作码（字节码显示 EQ 后跟 NE 而非 JZ），改为在发射 JZ 之后取操作数位置（同 WhileStmt 约定）。验收：匹配分支 10、含 break 6、通配 99，VM/C 一致。**遗留**：带 payload 绑定的 match（`INT(v) =>`）VM 端暂未提取字段（C 端支持），为后续项。
- **自举自我压测 + 修复 C 端 match `.tag` bug**（Batch 14.4，commit `4808bcf`）：用自举编译器（vatricc）编译 selfhost.vatr → 7783 行 / 196KB 的 selfhost.c（0.72s），gcc 1.3s 构建出独立编译器，**无代码/内存爆炸**；该独立编译器再编译链表（60）、冒泡（81，C+VM 双端）均正确，各 ~1ms。压测暴露一个**既有 C 端 bug**：`match (Kind::A)`（直接 EnumConstruct scrutinee）会发射 `switch ((A).tag)`，但 payload-less 枚举的值就是 tag（无 `.tag` 成员）→ 生成的 C 编译失败。修复 `emit_c_match_head`：payload-less 构造（nargs==0）视为 simple（对值 switch），payload 构造（nargs>0）保留 `.tag`。修复后 ast_depth.vatr（嵌套 match>while>if）双端编译并一致（exit 9）。

Vatric 的自举不仅是里程碑，更是持续的**自我优化与自我检验工具**——用 Vatric 编译 Vatric、跑大型用例，暴露生成代码的冗余与 bug。

## Batch 16：f64（IEEE 754 双精度）比特级一致 + 严格类型

- **词法**：新增 FLOAT token。`scan_digit` 后前瞻：`.` **后跟数字**则继续扫小数（`2.5`）；`.` 后非数字仍是 DOT（成员访问），故 `x.field` 和 `1.` 不受影响。科学计数法暂缓。
- **AST / Parser**：`Expr::FloatLit(byte* text)` 存字面量文本（如 `"0.1"`）；parse_primary 识别 FLOAT；`as` cast 扩展到 f64，构造 `Expr::AsCast(inner, ty)`（携带目标类型），取代仅枚举的 EnumAsInt。
- **Codegen（VM 后端）**：FloatLit 降为 `I2F(N) / I2F(10^F) / FDIV`（N=所有数字组成的整数，F=小数位数）——IEEE FDIV 是正确舍入的，故 `0.1` 产生最接近 0.1 的 double，与 C 的 `0.1` 比特一致。float 操作数发射 FADD/FSUB/FMUL/FDIV（比较用 FEQ/FLT/...）。**严格类型**：Binary 一侧 float 一侧 int → 编译报错（"type mismatch (i64 vs f64) -- use 'as'"）；`i64 x = 1.5` → 编译报错。无隐式转换。AsCast：f64→i64/i32/u8 = F2I（向零取整）；f64→u64 = **比特转型**（直通，f64 本就以其 64 位模式存储，揭示 IEEE 754 编码）；int→f64 = I2F。
- **VM**：FADD/FSUB/FMUL/FDIV/FLT/FLE/FGT/FGE 早已存在（f2d/d2f memcpy 比特转换）；新增 I2F(0x3A)、F2I(0x3B)、FEQ(0x3C)。
- **Cemit（C 后端）**：FloatLit 直接发射 C double 字面量（C 按 IEEE 754 编码）；f64 类型映射为 `double`；AsCast 发射 `(double)`/`(int64_t)` cast，f64→u64 用 `__vatr_f64bits` union 辅助（比特转型，无需 memcpy/string.h）。
- **避开坑**：`byte***` 三级指针破坏 Ctx 发射（前批）；重复 `digit_val`（parser+codegen）导致 selfhost C 重定义——改名 `cg_digit_val`。Vatric 无三元、无隐式 u8→i64，故 bool 返回和数字转换用 if/else 和本地 cg_digit_val。
- **验收（VM/C 一致，IEEE 754 比特级）**：黄金用例 `f64 c = 0.1 + 0.2; return c as i64;` → **0**（向零取整），全局和局部 `c` 均可；**比特级** `(c as u64) == 0x3FD3333333333334` → **1**（VM+C），证明 0.1+0.2 精确等于 0.30000000000000004（IEEE 754 0x3FD3333333333334）；严格类型 `i64 x = 1.5` 报错、`i64 + f64` 报错、`f64 + f64` = 4。定点自举 INTACT，CTest 5/5。

## Batch 17：地基加固与安全审计（外部审计驱动）

> 在 46ef557 之后收到一份针对 9ced7ab 的外部深度审计，指出若干可能引发信任危机的底层工程问题。本批暂停新特性，逐条核实并夯实地基。审计 5 条核实结论：① 自举门部分成立（build/ gitignored，但 tracked CMakeLists.txt 含 `add_executable(vatricc)`，真问题是 test_bootstrap.sh 未自动构建种子——**已修，见阶段二**）；② 全局名查表成立（`field_offset`/`field_type` 按字段名查扁平表首匹配，双 struct 同名字段/双 enum 同名变体会撞车——**已修，见阶段三**）；③ ctx_declare 越界**已修**（Batch 8.0 已改 `nlocals+nslots>cap`）；④ src/ 与 std/ 分叉成立（历次修 bug 只改 std/ 的 .vatr，src/ 的 C 源原样未动——阶段四 port）；⑤ 静默降级成立（**已修，见阶段一**）。

- **阶段一：静默降级 → 硬报错**（finding ⑤）：`loop_max()=8`、`brk_max()=32`、`scope_max()=64` 三处容量超限原先**静默降级**（循环>8 层不推帧、break/continue>32 不记录、作用域>64 不跟踪），产出**静默错误字节码**而非报错。现全部改为**编译期硬报错**（复用 Ctx 的 `has_error`/`error_msg` 机制，经 compile_program 的 emit_block 后检查传播到 driver）。改动：① 加集中式 helper `record_break_site`/`record_continue_site`（超限设 `has_error`，替换全部内联 brk/cont 记录点，含 match 臂隐式 break）；② `ctx_scope_push` 加 `scope_depth>=64` 硬报错；③ WhileStmt 推帧守卫加 `loop_depth>=8` 硬报错；④ BreakStmt/ContinueStmt 加 `loop_depth==0`（不在循环内）硬报错。
- **验收（全部编译期报错，拒绝生成畸形字节码）**：9 层嵌套 while → `error: loop nesting exceeds 8`；单循环 33 个 break → `error: too many break statements in one loop (max 32)`；65 层嵌套 if 块 → `error: scope nesting exceeds 64`；合法 8 层 while 回归正常；定点自举 INTACT，CTest 5/5。
- **排查中确认的语言限制**（非本批引入，属 finding ④ 分叉范畴）：用户程序函数声明须用 `i64 main(){}`（fixture 语法），`fn main()->i64` 是编译器自身 main.vatr 的语法、用户程序用会生成坏字节码；裸 `{ }` 块在语句级不被 parse_stmt 支持（LBRACE 只在 parse_block/match/struct/enum 体），深作用域测试须用嵌套 if。
- **阶段二：自举门可复现（一键自举）**（finding ①）：`test_bootstrap.sh` Stage 1 依赖 `build/vatricc`，但 `build/` 被 gitignore，全新 clone 后该种子二进制不存在 → 定点自举跑不起来（"幽灵二进制"）。且 Stage 7 冒烟测试还依赖 `build/vatrvm`（VM）。**修复**：脚本开头加 **Stage 0**——若 `build/vatricc` 或 `build/vatrvm` 缺失，自动 `cmake -S . -B build && cmake --build build --target vatricc vatrvm` 从 tracked 源码（`src/` + `CMakeLists.txt`）构建种子编译器与 VM；已存在则跳过。**验证（纯净环境）**：把工作树（排除 `build/`）复制到全新临时目录模拟 fresh clone，`bash scripts/test_bootstrap.sh` **一条命令**即全自动完成：Stage 0 构建种子 → 7 阶段全过 → 冒烟返回 42 → `SELF-HOSTING FIXED POINT: INTACT`。原位置（`build/` 已存在）Stage 0 自动跳过、行为不变。
- **阶段三：全局名冲突（命名空间隔离）+ `fn` 静默失败拦截**（finding ② + 顺手修）：① **字段/变体查表命名空间化**——字段表加并行 `field_owners[]`（存 struct 名）、变体表加 `variant_owners[]`（存 enum 名），`field_offset`/`field_type` 改 `(ctx, base_ty, fname)`、`variant_tag` 改 `(ctx, ename, vname)`；新增 `owner_matches`（归一化 base 类型：剥尾部 `*`/数组 `[..; N]` 后比较）与 `expr_type`（表达式类型推断）。② **C 后端同步**——`emit_c_enum` 给 payload-less enum 变体加前缀 `Enum_Variant`（C enumerator 全局命名空间），match 降级按 scrutinee 的 enum 名做命名空间 tag 解析。③ **`fn main()->i64` 拦截**——`parse_func_tail` 在 `)` 后遇 `->` 报错（Rust 风格非 Vatric），并用粘性 `had_error` 标志穿透顶层错误恢复循环，使 driver 真正中止（不再静默吐坏字节码）。
- **阶段三验收（VM/C 一致）**：双 struct（A/B 同名字段反序）`a.x + b.x` → **50**；双 enum（E1/E2 同名 `Add` 变体）match → **21**；`fn main()->i64` → 明确报错退出、不生成 .vbc；`var p = malloc(..)` 无类型 base 回退按名查表（selfhost_struct → 7）；定点自举 INTACT，CTest 5/5。
- **阶段四（降级处理，未全面 port）**：仅给 C 母编译器（`src/`）最易炸点加防护——`src/backend/vatr_codegen.c` 的 `loop_break[64]`/`loop_cont[64]` 在 `loop_depth >= 64` 时跳过推帧（while/for 两处），消除越界写（break/continue 读取处本有 `loop_depth > 0` 守卫）。不把 std/ 的所有新逻辑同步到 src/（C 母编译器终将被 Vatric 自身淘汰）。

## Batch 18：实战业务与标准库试炼

- **VM 字符串字面量支持**（任务 18.1 前置）：Vatric 的字符串字面量此前只在 C 后端可用（原生 C 字符串），VM 后端 `emit_expr` 无 `StrLit` case → 字面量不发射 → 变量得 0 → 空指针解引用。补齐：codegen 加字符串池（`strtab` 去重 + `intern_string`），`StrLit` 发射 `PUSH_STR <const_idx>`（opcode 0x05，VM 早已内置：按 const 索引查 string blob 压指针）；`assemble` 写入 const 表（tag=VBC_T_STR + blob offset）与 string blob。**关键坑**：最初用 `byte***` out-param 从 compile_program 传字符串表给 driver，而 **cemit 无法发射三级指针**（Batch 15 payload enum 同坑），导致编译器编译自身时整个 compile_program 函数体被丢到文件作用域、自举 C 编译失败。改用 `struct StrTab { byte** data; u64 n; }` 指针传递（cemit 安全）。**验收**：`my_strlen("hello")+my_strlen("")+my_strlen("Vatric systems language")` → **28**（VM/C 一致）。
- **性能基准**（任务 18.3）：1000 万次斐波那契（mod 1e9+7）密集循环。**编译**（mother 生成 C）0.044s；**C 后端**（gcc -O3）执行 **0.044s**；**VM 后端**执行 **0.461s**。VM 约为 C -O3 的 **10 倍**耗时（栈式解释器 vs 原生码，符合预期量级），双后端结果一致（exit 182）。

## Batch 19：原生 u32/i32 类型与自动截断

- **u32/i32 类型**：类型系统是字符串制（"i64"/"u8"/"u32"），新增 u32/i32 只需：`size_of_type`/`array_elem_size` 把 u32/i32 当 8 字节（VM 槽，存掩码 i64）；`cemit.out_ctype_base` 加 `u32→uint32_t`（i32→int32_t 原有）；parser 的 `as` cast 加 u32。**VM codegen 自动截断**：新增 `expr_is_u32`/`type_has_u32`，在每个 Binary/BitNot/AssignStmt/IndexStore 发射后，若操作数或目标是 u32，自动插入 `AND 0xFFFFFFFF`（模拟 32 位溢出）。C 后端 uint32_t 原生截断，无需插入。
- **SHA-256 用 u32 重写**（任务 18.2 重构）：`examples/sha256.vatr` 全部改用 u32，**手动 `& 0xFFFFFFFF` 从 19 处降到 0**（仅注释残留 1 处），代码像 C 一样干净。
- **关键坑**：① cemit **无法发射函数体内的裸嵌套块 `{ byte* bt = ...; }`**（会把整个函数体丢到文件作用域，自举破裂）——IndexStore 掩码改用 `type_has_u32` helper 避免裸块；② 加 `expr_is_u32` 时误改了 `expr_is_float`（AsCast 查 u32、多了 Index case）→ 严格 float 检查误判，已修复并拆分两函数。
- **验收**：u32 版 SHA-256 双后端 H0&0xFF=**191**、全 8 字之和&0xFF=**247**（VM/C/Python 三方一致）；定点自举 INTACT，CTest 5/5。
- **性能对比（20 万次 SHA-256 压缩，malloc 地址种子防 gcc -O3 常量折叠）**：
  | 后端 | u32 原生 | i64 手动掩码 | 结论 |
  |---|---|---|---|
  | C gcc -O3（防优化真实耗时） | **0.055s** | 0.092s | u32 快 ~40%（native uint32_t vs int64_t+每步掩码） |
  | VM（精确掩码优化后） | 10.08s | 10.16s | 持平（掩码优化消除了 u32 的 21% 回退） |
  | 编译耗时（Vatric→C） | 0.065s | 0.056s | 同量级 |
- **防常量折叠**：基准循环用 `u64 seed = malloc(1)` 的运行时地址作种子，`sha_once(seed + i)` 使每次迭代数据不同——gcc -O3 无法在编译期算出结果（两次运行 exit code 随机不同即证明非折叠）。VM 后端是解释器逐条执行，本就不会折叠。
- **VM 精确掩码优化**：u32 自动截断原本在每个 Binary 后都插 `AND 0xFFFFFFFF`（含 AND/OR/XOR/SHR 这些本不需掩码的运算），导致 u32 比 i64 手写慢 21%。新增 `u32_op_needs_mask`，只在真正会溢出的 ADD/SUB/MUL/SHL 后掩码，位运算/右移跳过——u32 的 VM 性能回退归零。

## Batch 22：边界校验与错误处理加固（外部扫描驱动）

对 C 参考实现（src/）与自举源码（std/）两侧同步加固，覆盖参数、缓冲、解析、类型、VM 运行时五类边界情况。所有异常输入现返回编译/运行时错误而非崩溃。

- **参数与函数注册**：字节码后端参数数 >255 报错拒绝（原强转 `uint8_t` 越界写）；std/codegen 同步参数上限 + 重名函数检测；类型检查 pass 3 拒绝重名函数（原按名查找返回首个同名签名，重名致参数列表越界读）；`build_function` 循环上界取节点自身参数数与签名参数数的较小值（纵深防御）。
- **缓冲与字面量**：`gen_float_lit` 超长浮点字面量按 `sizeof(buf)-1` 截断（原 `buf[n]=0` 越界）；模块加载按实际读取长度拷贝源码（原 `strlen` 遇内嵌 NUL 致分配与扫描长度不一致）。
- **解析健壮性**：表达式嵌套深度上限 100（防对抗性嵌套括号耗尽栈）；`Parser` 加 `depth` 字段（src 逐字段初始化补 `depth=0`，std 扩分配 64→72）；enum 变体名 `expect()` 判空（畸形 enum 不再空指针解引用）；**std/parser `p_error` 设置 `had_error` 粘性标志**——原可恢复错误被顶层恢复循环吞掉，超参数等错误静默产出错误结果。
- **类型解析**：`resolve_type` 数组长度严格校验节点类型（原读联合体错误成员致非法指针解引用）。
- **VM 运行时（异常字节码安全契约）**：`native_print/puts` 指针经 `reg_contains` + 有界 NUL 扫描校验；`native_free` 仅释放堆块、拦截值栈/字符串区（原可释放解释器自有内存致释放后使用）；`NEW_ENUM` 要求 `total >= 4` 才写 4 字节 tag；`reg_contains` 改减法式包含判断防 `p+sz` 整数回绕；`Region` 加 `heap_owned` 标志区分堆块与解释器自有区。
- **CUDA 后端**：`ps_ensure` 立即提交每次成功的 realloc（原部分失败留悬空指针）。
- **验收**：重名函数/256 参数/超长浮点/深度嵌套/异常指针/非堆释放等边界情况均返回明确错误；合法程序与自举不受影响。定点自举 INTACT，CTest 5/5。

## Phase N1：脱离 C/GCC 的原生 x86-64 后端（binutils 直出机器码）

`std/backend/x86_64.vatr` 直接从共享 AST 发射 GNU as（Intel 语法）汇编，驱动再调 `as` + `ld`（binutils，**不经 gcc**）产出原生可执行文件。这是甩掉 C 编译器拐杖的第一步：Vatric → 汇编 → 机器码，全程无 C 编译器在环。

- **`_start` 蹦床**：自供入口（无需 libc/crt0）——`call main` 后用 Linux `exit` syscall（rax=60，rdi=main 返回值）退出，保留 "main 返回退出码" 语义，`as`+`ld` 即可出可运行二进制。
- **全栈溢出求值（step 2）**：每个局部变量落在固定 `[rbp - 8k]` 槽（序言 `push rbp`/`mov rbp,rsp`/`sub rsp,N`，N=8×槽数向上取整到 16 倍数）；二元运算把 lhs 压栈、求 rhs、`mov rcx,rax`、`pop rax` 再合并，任意嵌套深度无需寄存器分配；有符号 `/`、`%` 用 `cqo`+`idiv rcx`；立即数超有符号 32 位范围时用 `movabs`（边界用十六进制字面量 + `0 - x` 算术取负，绕开自举解析器拒绝数值后缀/负十进制判为无符号的坑）。
- **函数调用 + System V AMD64（step 3）**：参数按序进 `rdi,rsi,rdx,rcx,r8,r9`（>6 暂报错，压栈留后续）；被调方序言把传入寄存器实参存进参数槽，函数体读参数与读局部完全一致。**核心坑**：call 期间 rsp 纹丝不动——参数用固定栈帧 scratch 槽（非 push）、待存 rcx 也落固定槽，故到达每个 `call` 时 rsp 恒 16 对齐，无需 call 前补齐。**踩到并修掉的真实 bug**：rax 承载 call 返回值，call 后任何 `pop rax`/恢复 rax 都会用陈旧预存值覆盖它（曾致 `add2(2,3)`=3、`muladd`=6）——改为只保存 rcx、rax 不保存，返回值原样留存。
- **最小控制流（支撑递归）**：`if`/`while` 条件求值到 rax → `test rax,rax` → rsp 中性跳转到全局唯一 `.L` 标签；比较运算 `cmp`+`setcc`+`movzx` 产 0/1。标签计数器挂在共享 `ce::Out`（`label_n` 字段），因 Vatric 无模块级可变全局变量。本 codegen 仅用 rax/rcx/rdx（皆 caller-saved）作 scratch、rbp 作帧指针，不用 rbx/r12-r15，故无需 callee 保存。
- **验收（原生 as+ld 直出，无 gcc）**：`test_call` muladd(7,6)=49、`test_recursion` fact(5)=120、`test_fib` fib(10)=55（双递归）、`test_math`=100（十种运算自校验）。定点自举 INTACT，CTest 5/5。
- **自举后自举（bootstrap-after-bootstrap）验证**：`scripts/test_bootstrap.sh` 7 阶段全过（含固定点比对）之外，额外把自举产物再迭代一代——`vatricc_bootstrapped` 重新编译 `selfhost.vatr` 产出 `vatricc_bootstrapped2`，两代 C 输出**逐字节一致**（stage2==stage3，且 mother==stage2，整条链不动点），且第二代编译器走**原生 x86 后端**编译 `test_call`/`test_fib` 并运行，退出码 49/55 正确。证明自举产物自身是完整的、可继续自举的编译器。

## Batch 15：match 的 payload 绑定（让 `INT(v) =>` 双端可用）

- **f64 payload 报错调查**：`enum_match.vatr` 在三个编译器全挂，根因**与枚举无关**——是 **float 字面量 `2.5` 不被词法化**：`scan_digit` 遇 `.` 停止（`.` 被当作 DOT 成员访问），`2.5` → `2 . 5`。`f64` 作为**类型**是支持的（`f64 x = 5` 可编译）。补 float 字面量需 FLOAT token + 词法 + 解析 + f64 算术，是独立特性（暂缓）。
- **payload 枚举构造**：发现 VM 早已内置 **NEW_ENUM (0x2D)** opcode（弹出 n 个 payload、malloc 块、存 4 字节 tag 于偏移 0、各 payload 于 union_offset+i*8、压块指针），但 codegen 从未发射。现 payload 变体发射 NEW_ENUM（payload 先入栈，再 NEW_ENUM 带 tag/union_offset=8/total=8+n*8/count/各 payload offset+size），与 C 端 tagged struct 比特一致。**关键**：payload 枚举的**每个变体**（含无 payload 的 `None`）都构造为块指针，表示统一，match 才能一致解引用 tag——起初 `None`（nargs==0）被压成裸 tag，`unwrap(None)` 解引用地址 1 崩溃。
- **match payload 绑定**：payload 枚举 scrutinee（经新增 payload-enum 名册 + `ctx_is_payload_enum` 判定）求值到临时槽，每具名分支 `LOAD tmp + DEREF 4`（NEW_ENUM 存 4 字节 tag，读 8 字节会混入 malloc 垃圾）比对 tag，命中后把各 payload 绑定到新作用域的 i64 槽（`LOAD tmp + 偏移 8+b*8 + DEREF 8 + STORE`），再执行分支体；break 仍经 brk_sites 退出。payload-less match 保留原 DUP 比较链。
- **避开 `byte***` 三级指针**：起初用 `byte***` 存每变体 payload 类型，导致 C 后端无法发射 Ctx 结构体（Vatric/cemit 不支持三级指针，整个 Ctx 被丢弃，自举报 "undefined struct Ctx"）。VM 上 payload 值 regardless 类型都是 8 字节，故绑定为 i64、只跟踪 payload 数量（variant_np），删掉三级指针后自举恢复。
- 验收：`enum Option { Some(i64), None }`，`unwrap(Some(42)) + unwrap(None)` → **42**（双端一致）；payload-less match、struct 数组、链表、冒泡、for-continue 全部回归通过；定点自举 INTACT（三级指针删除后恢复）。

- **复合数据结构 struct 数组 + 实战验证**（Batch 12）：侦查 struct 的数组与指针三形态。① 基础 struct 局部变量 + 字段访问（`Point p; p.x`）开箱即用；③ 结构体指针 `Point* p=malloc(80); p[1].y` 步长正确（16 字节，`elem_stride` 早已查结构体尺寸表）；② **结构体数组 `[Point; 5] pts` 原先断了**——`array_elem_size`（codegen）与 `cemit_narrow_array_elem`（C 后端）只认 `T*`/i64/u64 元素，把 struct 名当「窄元素」拒绝。已修：codegen 查结构体尺寸表（Point→16），cemit 只拒绝真正的窄基元（byte/u8/i32）。**附带收获**：结构体数组自动获得越界 trap（`pts[5].x`→`idx=5,size=5`）。
  - **实战压测（真实算法，双后端一致）**：单链表（`struct Node { i64 val; Node* next; }` 自引用、`->` 箭头字段访问、`push` 函数**返回指针**、`while(cur!=0)` 遍历求和→60）、冒泡排序（`Item* arr=malloc(80)` 结构体指针数组、嵌套 while、字段 swap，排序 5,3,8,1,4→1,3,4,5,8→校验 81），VM/C 全部一致且确定（多次运行结果相同）。**未遇阻**：返回指针、自引用 struct、指针比较 `!=0`、`->` 均可用。唯一约定：裸指针字段用 `->`，索引/局部用 `.`（与 C 一致）。

## 性能基准：SHA-256 三后端对比（原生机器码 vs gcc -O3 vs 解释器）

`examples/sha256_bench.vatr` 跑 **200000 次链式 SHA-256 压缩**，同一份源码在三个后端执行，校验和必须一致（三后端退出码均为 **239**，与独立 Python 参考实现一致）。

- **防常量折叠**：初始 seed 经 `malloc(8)` 写入并读回（gcc -O3 无法透视堆，循环不会被折叠），且每轮的消息块由运行中的哈希状态 + 循环计数器重建，200000 轮互相链式依赖，无法展开或折叠。
- **可移植写法**：i64 字 + 显式 `& 0xFFFFFFFF`（不依赖各后端 u32 截断差异）、堆缓冲 + 指针索引（不用局部数组），故同一源码可跑 C / 原生 / VM 三个后端。

本机实测（单核，执行耗时取 5 次运行的最小值）：

| 生成方式 | 编译/生成命令 | 执行耗时 | 相对 C 后端 |
|---|---|---:|---:|
| **C 后端**（性能天花板） | 母编译器产 `.c` → `gcc -O3` | **78 ms** | **1.0x** |
| **原生后端**（Vatric 直出机器码） | `vatricc_native` 产 `.s` → `as` → `ld` | **521 ms** | **~6.7x** |
| **VM 后端**（字节码解释器） | `build/vatricc --backend=vm` 产 `.vatbc` → `vatrvm` | **8618 ms** | **~110x** |

原生后端的编译链路耗时（该程序 `.s` 共 1649 行 / 30 KB）：

| 阶段 | 耗时 |
|---|---:|
| Vatric 原生后端发射 `.s` | ~4 ms |
| `as` 汇编 → `.o` | 3 ms |
| `ld`（`gcc -no-pie` 作链接器）→ 可执行文件 | 12 ms |
| **合计（发射 + 汇编 + 链接）** | **19 ms** |

解读：原生后端零寄存器分配、全栈溢出求值，仍达到 gcc -O3 的 **~15%** 吞吐（6.7x 差距）——这是完全独立于 GCC 的机器码在跑密码学算法。VM 逐字节解释，慢约两个数量级，符合解释器预期。

> **Phase A1（常量折叠 + 死代码消除）已落地**：AST 层一遍优化（`std/parser/ast.vatr` 的 `optimize_program`，在 `resolve_paths` 之后、任何后端之前），C / 原生 / VM 三后端共享。对常量密集程序效果显著（`(2+3)*(4+6)-1` 折成单条 `mov rax, 49`，`return` 后的死语句被删）；但 **SHA-256 基准本身无可折叠常量、无死代码**，`.s` 仍 1649 行、耗时基本不变——它的瓶颈是 217 次 `push` / 215 次 `pop` 的全栈溢出求值，要靠 Phase A2 的线性扫描寄存器分配消除。

> **Phase A2（寄存器操作数栈 + 叶函数内联）已落地**：原生后端的表达式子结果改用深度索引的 callee-saved 寄存器（`rbx`/`r12`–`r15`）而非 `push`/`pop`（基准里 `push`/`pop` 从 215/215 降到 **6/6**）；AST 层新增 `inline_program`（`std/parser/ast.vatr`，在折叠之前运行），保守地内联小型纯叶函数——`rotr` 被内联后基准里 **`call rotr` 从 10 处归零**。SHA-256 基准 **531ms → ~369ms（约 1.44x）**，C / 原生 / VM 三后端共享。剩余瓶颈是轮函数的循环变量 `a..h` 仍住在栈槽（外加 `W[ri]`/`K[ri]` 访存），再压进 250ms 以内需要把循环变量跨语句提升到寄存器（活跃性分析）。

> 注：C 后端由 **C 构建的母编译器**（`mother`）发射 C 源；原生构建的编译器在 `cemit` 的 `out_ctype` 上有一处已知误编译（见 `MEMORY.md`，待修），不影响本基准。VM 的按位运算（`& | ^ << >> ~`）此前 C 种子 codegen 未发射，本次已补齐（`src/ir/vatr_bc.c`；运行时 opcode 早已存在）。

## 优化档位：opt0（默认）与 opt3（性能敏感）

`VATR_OPT` 控制前端优化强度（在 `resolve_paths` 之后、任何后端之前；C / 原生 / VM 三后端共享）：

- **opt0（默认）**：叶函数内联（如 `rotr`）+ 常量折叠 + 死代码消除 + 原生后端操作数栈/循环提升。**编译器自身与自举链始终用 opt0。**
- **opt3**：额外内联「void 直线型函数」（如 Blake2b `g`）与「单次调用的 void 函数」（如 `aes_encrypt` / `compress`）。这会把原本因调用而无法提升的热循环变成 **call-free**，从而激活 6 寄存器循环提升（promotion）。准入按膨胀 < ~58% 控制，超阈值不内联。

本机实测（单核，native 中位 9；opt3 相对 opt0）：

| 内核 | native opt0 | native opt3 | 变化 | `.s` 膨胀 | vs C-O2 |
|---|---:|---:|---:|---:|---:|
| sha256 | 238 ms | 241 ms | ~0% | 0% | ~3.0x |
| blake2b | 102 ms | 77 ms | **−24.5%** | +50.2% | ~3.1x |
| aes | 341 ms | 309 ms | **−9.4%** | +3.1% | ~3.1x |

数值 / 密码学等性能敏感内核推荐 `VATR_OPT=3`；三后端校验和在 opt0 / opt3 下一致。

> **opt3 自举已验证 INTACT（Batch 37 修复后）。** 此前 `VATR_OPT=3` 编 `selfhost.vatr` 会触发一处 `cemit` + 内联的枚举-match 缺陷：内联某个 helper 后，其体内 `match(<枚举绑定>)` 的推断类型丢失，C 后端误发 `(<x>).tag`（`<x>` 非结构体）→ 生成的 C 编译失败（实测在 `emit_x86_expr` 的 `match(op)` 处触发）。根因是 `cemit` 展开 match 臂时只**声明**了 payload 绑定、却没把其类型登记进「声明类型环境」；现修复为「登记绑定类型 + 按臂作用域保存/恢复」。验证：`VATR_OPT=3` 下 mother→boot1→boot2 的 **C 定点 `sh1.c==sh2.c`**、原生三阶段 **`stage1.s==stage2.s==stage3.s`** 均字节一致；三内核与 `enum_*`/`globals`/`consts`/`array_lit`/`memory_hard`/`rand_nest_loop` 等 fixture 在 opt0/opt3 下校验和一致。**opt3 仍为 opt-in，默认 opt0 不变**（非性能敏感场景无需膨胀）。

## 泛型函数（Batch 39）

Vatric 支持**泛型函数**：在函数名后写 `<T, U, ...>` 声明类型参数，单态化（monomorphization）在 `resolve_paths` 之后、内联之前把每个具体调用实例化为独立的具体函数（三后端零改动，按普通函数发射）。

```vatr
i64 sumn<T>(T* a, u64 n) {
    T s = 0;
    u64 i = 0;
    while (i < n) { s = s + a[i]; i = i + 1; }
    return s;
}

i64 main() {
    i64* p = malloc(40);
    /* ...填 p... */
    i64 a = sumn(p, 5);        /* 类型推断：由 p 的 i64* 推出 T = i64 */
    i64 b = sumn::<u64>(q, 5); /* turbofish：显式指定 T = u64 */
    return a + b;
}
```

- **类型推断**：从实参类型推断类型参数（如 `sumn(p, 5)` 由 `i64*` 推出 `T = i64`）；多个实参推断同一 `T` 必须一致，否则报 `conflicting type inference`；无法推断时报 `cannot infer type parameter`。
- **turbofish**：`name::<T1, T2>(...)` 显式给出类型实参，绕过推断。
- **实例化**：生成 `__vatr_g_<name>__<类型后缀>`（`*` → `p`，多类型参数用 `_` 连接，如 `__vatr_g_sumn__i64`、`__vatr_g_pair_map__i64_u64`）；同一 `(模板, 类型实参)` 只生成一份（按 mangled 名去重）。
- **拒绝规则**：泛型体内 `match(<类型参数变量>)` 静态报 `cannot match on type parameter`；递归实例化深度超 64 报 `generic instantiation depth exceeds 64`。
- **opt3**：单态化产物带 `no_inline` 标记，opt0/opt3 的内联器都跳过它（避免代码膨胀）。

**阶段 1 限定**：类型实参接受**非嵌套或嵌套类型**（`i64`/`u64`/`byte`/指针 `T*`/结构体名/嵌套 `A<B<C>>`）；`match(T)`、trait、const generic 暂不支持；`sizeof` 已在 Batch 40 支持。多层嵌套泛型 `A<B<C>>` 正常工作（Batch 41：parser 在泛型上下文把 `>>` 从 SHR 拆成两个 `>`）。**已知限制**：模块前缀在 `resolve_paths` 期已扁平化，跨模块同名泛型冲突属既有扁平化缺陷，本轮不处理。

`tests/test_generics.sh`（已挂入 CTest，`generics`）断言：`sumn<i64>`（推断）与 `sumn<u64>`（turbofish）两实例去重且 C / 原生 / VM 三后端一致；`id::<i64>(42)` → 42；以及上述拒绝规则均以错误中止。

## 泛型结构体（Batch 40）

在结构体名后写 `<T, U, ...>` 声明泛型结构体；实例化时显式给出类型实参（结构体类型实参**不做推断**）：

```vatr
struct Pair<T, U> { T first; U second; }   /* C 风格字段：type name; */

i64 main() {
    Pair<i64, byte> p;   /* 显式实例化：__vatr_g_Pair__i64_byte */
    p.first = 40;
    p.second = 2;
    return p.first + p.second;   /* 42 */
}
```

- 实例化由同一个 `mono` pass 完成：遍历变量声明、函数参数、返回类型、结构体字段、全局变量、数组元素类型中的 `Base<...>`，生成 `__vatr_g_<Name>__<后缀>`（`*`→`p`，多参数 `_` 连接）并注册为普通结构体——三后端零改动。
- 字段按 8 字节均匀布局（`first@0, second@8`）；结构体按值返回遵循现有 sret 约定（>16 字节用隐藏指针），泛型实例化后即普通结构体，自动适用。
- 实例化结构体会按字段依赖做拓扑排序（被引用者先于引用者定义），满足 C 后端的「incomplete type」规则与 VM 的布局扫描。
- **嵌套**：多层嵌套 `A<B<C>>` 正常工作（Batch 41：parser 在泛型上下文把 `>>` 从 SHR 拆成两个 `>`，`x >> 2` 不受影响）；嵌套结构体的 `sizeof` 也正确（按字段 `max(size,8)` 累加）。泛型函数与泛型结构体可组合（如 `fn f<T>(p: Pair<i64, T>)`）。

## sizeof（Batch 40）

`sizeof(T)` 或 `sizeof(expr)` 返回类型大小（字节，u64 常量），在单态化时折叠为整数字面量，因此三后端天然一致。

```vatr
extern public void* malloc(u64 n);
T* alloc<T>(u64 n) { return malloc(sizeof(T) * n); }   /* sizeof(T) 按实例折叠 */

i64 main() {
    i64* p = alloc::<i64>(5);        /* malloc(8*5) */
    i64 a = sizeof(i64);             /* 8 */
    i64 b = sizeof(byte);            /* 1 */
    i64 c = sizeof(Pair<i64, byte>); /* 16 */
    return p[0];
}
```

- 大小规则：`byte/u8`=1，`i32/u32/f32`=4，`i64/u64/f64`/任意指针=8，结构体=`字段数×8`，数组 `[T; N]`=`sizeof(T)×N`。
- `sizeof(T)` 在泛型函数体内先做类型替换（`T`→具体类型）再折叠；`sizeof(变量)` 回退到该变量的声明类型。
- 仅支持 `sizeof(类型名)` / `sizeof(简单变量)`；复杂表达式 `sizeof(a+b)` 暂不支持。

## v1.2.0：五路径语义一致性（native-consistency）

Vatric 的三大后端在自举编译器下实现了 100% 语义一致。`tests/test_five_paths.sh`（已挂入 CTest，`five_paths`）对同一份源码断言 5 条路径退出码完全相同：

| 路径 | 链路 |
|---|---|
| 1 | 母编译器（C 构建的自举编译器）→ C 后端 → `gcc` |
| 2 | 原生编译器（母编译器产出的 x86 编译器）→ C 后端 → `gcc` |
| 3 | 原生编译器 → 原生 x86-64 汇编 → `as` + `gcc`（链接） |
| 4 | C 种子编译器 → VM 字节码 → `vatrvm` |
| 5 | 原生编译器 → VM 字节码 → `vatrvm` |

任一后端与其余不一致即测试失败。这条守门线正是为了防住本次修掉的几类后端分歧：原生后端词法作用域（扁平槽表遮蔽参数）、嵌套 `match` 载荷绑定互相踩、`cemit` 把 payload-less 枚举数组元素发成 `struct`、以及 `std/codegen` 的 `native_lookup` 漏配 `__vatr_print`/`puts`（VM 调用未知函数）。CI 用 `enum_match`（枚举/match）与 `rand_nest_loop`（循环/算术）两个全路径可跑的 fixture 验证。

## Batch 23-24：语言特性补齐 + 内存硬挖矿内核

本阶段把 Vatric 从「能自举」推进到「能写工业级挖矿算法」，补齐了系统语言的最后几块基础设施：

- **顶层命名常量** `const NAME = <expr>;`（`std/parser/parser.vatr`）：解析期把常量内联为 `IntLit`（无存储、零运行时开销），因此 C / 原生 / VM 三后端天然一致。`consts.vatr` → **42**。
- **局部数组字面量初始化** `[T; N] name = { e0, e1, ... };`（新 AST 节点 `Expr::ArrayLit`）：原生后端逐元素存入栈槽，C 后端直出 `int64_t name[N] = {...};`，VM 逐槽 `STORE`。`array_lit.vatr`（四个 SHA-256 K 常量求和 `& 0xFF`）→ **157**。顺带修正了聚合体清零方向（数组/结构体从 `[rbp-off]` 向高地址生长），消除了清零写穿相邻局部变量的隐患。
- **全局数据段 `.data` / `.bss` 与原生全局变量**（`std/backend/x86_64.vatr`）：原生后端此前只有栈，全局变量被静默读成 0。现发射 `.data`（常量初始化，`.quad`）与 `.bss`（`.zero`，加载时自动清零），所有非局部 `Var`（读 / 写 / 取址 / 静态类型）改走 RIP 相对寻址 `[rip + name]`；结构体 / 数组全局返回地址（`lea`）。C 后端发 `int64_t G = 42;` / `int64_t G[N];`；VM 在启动时把全局数组 `malloc(N*stride)`、基址存入全局槽（复用指针索引路径）。`globals.vatr`（全局计数器 + 全局数组，跨函数读写）三后端 → **48**。

### 内存硬内核基准：Scrypt ROMix 风格（1 MB 随机读写）

`tests/fixtures/memory_hard.vatr` 用一个 **1 MB 全局 Scratchpad**（`[i64; 131072]`，原生后端进 `.bss` 占 1 MB）经位运算填满，再跑 **10000 次链式随机读-改-写**：每步由当前状态 `% 131072` 算出索引、读取该字、混入、写回——正是 Scrypt / RandomX 里受内存带宽约束的核心访问模式（瓶颈是随机全局访存，而非算力）。`mix` 每步掩到 32 位以保证值非负，从而 `>>` 与 `%` 在三后端语义一致。

本机实测（单核，5 次运行最小值）：

| 后端 | 全局存储策略 | 校验和 | 执行耗时 |
|---|---|---:|---:|
| **原生 x86-64** | `.bss` 内联 1 MB 全局数组 | **96** | **~2 ms** |
| **C**（`gcc -O2`） | 文件作用域 `int64_t Scratchpad[131072]` | **96** | **~1 ms** |
| **VM** | 启动时 `malloc(1MB)`，基址存全局槽 | **96** | **~15 ms** |

三后端校验和完全一致（**96**）。完全独立的原生后端在 1 MB 全局内存随机读写上稳定 ~2 ms，验证了 `.data`/`.bss` + RIP 相对全局寻址能扛住内存带宽压测。

## Batch 25：原生 x86 三阶段自举（native-bootstrap）

`scripts/test_native_bootstrap.sh`（已挂入 CTest，`native_bootstrap`）证明**原生 x86-64 后端可以独立自举**——整条链只用原生后端发射汇编，`as` 汇编、`gcc` 仅作**链接器**（不生成 C 代码）：

| 阶段 | 命令 | 产物 |
|---|---|---|
| mother | `build/vatricc std/compiler/main.vatr -o mother`（LLVM 种子构建） | mother |
| stage1 | `mother` + `VATR_TARGET=x86` 编译 `selfhost.vatr` → `as` + `gcc -no-pie` | `vatricc_native` |
| stage2 | `vatricc_native` 再编译 `selfhost.vatr` → `as` + `gcc -no-pie` | `vatricc_native_stage2` |
| stage3 | `vatricc_native_stage2` 再编译 `selfhost.vatr` | `stage3.s` |

**定点判定**：`stage2.s == stage3.s`（字节完全一致）。本机实测：`selfhost.vatr` 的 `.s` 为 **1,845,637 B**，`stage1.s == stage2.s == stage3.s` 三者字节一致；stage1 构建（含 `as`+`gcc`）约 1.0 s，stage2/stage3 发射约 0.4 s / 0.27 s。stage2 再编译 `enum_match`(159) / `rand_nest_loop`(206) / `memory_hard`(96) 三个 fixture，原生结果与既有基准完全一致。

**与 C 后端自举链的关系**：`test_bootstrap.sh` 与 `test_native_bootstrap.sh` 共享同一份 `std/` 源码与前端（词法/语法/resolve/inline/opt），区别只在**代码生成路径**——前者走 C 后端（mother→`.c`→`gcc`，比较 `.c` 文本），后者走原生后端（`.s`→`as`+`gcc` 仅链接，比较 `.s` 文本）。两条链都要求自举产物对同一输入逐字节复现。

**已知限制**：
- 多模块链接：当前自举由 `selfhost_merge.py` 把 8 个模块合并为单文件 `selfhost.vatr` 再编译；尚无增量 / 多目标文件链接。
- 性能：原生后端零寄存器分配（表达式全栈求值 + 深度索引 callee-saved 操作数栈 + 无 call 循环提升），SHA-256 基准约为 `gcc -O3` 的 ~15%（~6.7x 差距）。
- 未实现特性：f64/部分高级特性在原生后端的覆盖有限；GPU/CUDA 走独立路径。

## Batch 26：纯 Vatric 密码学内核（Blake2b）

`tests/fixtures/blake2b.vatr` 用纯 Vatric 实现 BLAKE2b-256 单块压缩（RFC 7693）：IV + 参数块、12 轮 G 函数混合（64 位加法 / ROTR / XOR）、最终 XOR 折叠。与 Python `hashlib.blake2b(digest_size=32)` 逐字节一致（校验和 = 32 字节摘要求和 `& 0xFF`：`"abc"`=115、`""`=157；程序返回 `115 ^ 157 = 238`）。三后端一致（`tests/test_blake2b.sh`，CTest `blake2b`）。

- **ROTR 掩码安全写法**：`((x >> n) & ((1 << (64-n)) - 1)) | (x << (64-n))` —— 因为原生（`sar`）与 VM（`SHR`）后端对 `>>` 一律算术移位、不区分 u64；掩码清掉符号扩展位，使旋转在三后端都是真正的 64 位循环。64 位加法三后端自然回绕（补码）。
- **性能基准**（`examples/blake2b_bench.vatr`，10 万次链式压缩，malloc 种子防折叠，校验和 182 三后端一致）：

| 后端 | 100k 压缩耗时 |
|---|---:|
| C `-O3` | 19 ms |
| C `-O2` | 126 ms |
| **原生 x86-64** | **246 ms** |
| VM | 6702 ms |

### AES-128 轮函数（FIPS-197）

`tests/fixtures/aes.vatr` 用纯 Vatric 实现 AES-128 单块加密（FIPS-197）：密钥扩展、SubBytes（S 盒）、ShiftRows、MixColumns（GF(2^8) xtime）、AddRoundKey。用 FIPS-197 附录 B 向量验证：key=`00..0f`、plaintext=`00112233445566778899aabbccddeeff` → ciphertext=`69c4e0d86a7b0430d8cdb78070b4c55a`（与独立 Python 实现一致）；程序返回 16 字节密文求和 `& 0xFF = 29`，三后端一致（`tests/test_aes.sh`，CTest `aes`）。

- **性能基准**（`examples/aes_bench.vatr`，10 万次链式加密，malloc 种子防折叠，校验和 185 三后端一致）：

| 后端 | 100k 加密耗时 |
|---|---:|
| C `-O3` | 69 ms |
| **原生 x86-64** | **459 ms** |
| VM | 7999 ms |

### 本轮发现并修复/记录的后端缺口

- **数组退化（array decay，已修复）**：把局部数组作为实参传给指针参数时，原生与 VM 后端都错误地加载 `a[0]`（首元素）而非 `&a`（地址）——只读调用因被内联而掩盖，带写入的调用才暴露。已修复：原生 `std/backend/x86_64.vatr`、VM `std/codegen/codegen.vatr` 在局部数组作为值时发射地址（`lea` / `ADDR`）。
- **>6 个参数的栈传参（未修复，本轮仅规避）**：SysV 第 7 个及以后的参数应经栈传递，但原生后端调用方只把实参弹进 6 个寄存器、被调用方前序也不从栈拷贝——>6 参数的函数（未被内联时）拿到垃圾。自举编译器自身所有函数 ≤6 参数故未触发。Blake2b 用**全局状态 + ≤6 参数函数**规避（不传数组、不超 6 参）。最小修复方案：调用方按 SysV 顺序在栈上保留第 7+ 参数（16 字节对齐）、被调用方前序从 `[rbp+16+…]` 拷入参数槽——聚焦的 ABI 改动，待专门一轮实现。
- **VM 局部槽上限 255（未修复，本轮规避）**：VM 的 `LOAD/STORE/ADDR` 槽号是 u8（`emit_slot` = `low8`，运行时 `rd_u8`），一个函数内局部槽超过 255 会截断——例如 `[i64;256]` 局部数组会把其后的局部变量挤到 ≥256 槽并回绕、别名到数组元素。AES 的 S 盒原本用 256 元素局部数组字面量，在 VM 上被此限制破坏（校验和错、越界崩溃）。规避：改用 256 条直接 `SBOX[i]=v` 赋值（全局数组按下标指针寻址、不占局部槽）。最小修复：把槽号从 u8 扩到 u16（改 `emit_slot`、运行时 `rd_u16` 及对应 opcode 操作数宽度）。
- **符号名 `ST` 与 GAS x87 寄存器冲突（踩坑记录）**：全局数组命名为 `ST` 时，原生后端发出的 `lea rax,[rip + ST]` 被 GAS 把 `ST` 当成 x87 `st` 寄存器而报 `not a valid base/index expression`。避免用 `ST`/`st` 等作全局名（已改为 `STATE`）。

## 挖矿原语：CPUID 门控 + AES-NI/SHA-NI 内建（Batch 45）

面向 RandomX/加密挖矿热路径的 CPU 特性检测与 AES-NI 内建。

### CPU 特性检测 `cpu_has(feat)`

`cpu_has("aes")` / `cpu_has("sha")` 返回 `0`/`1`（`feat` 为字符串字面量）。

- **原生 x86-64**：发 `cpuid`——AES-NI 为 leaf1 ECX bit25，SHA-NI 为 leaf7 subleaf0 EBX bit29（`push/pop rbx` 保护）。
- **C**：`(__builtin_cpu_supports(feat) != 0)`（该内建返回非 1 的位掩码，故归一化）。
- **VM**：无 CPUID，返回 `0`，从而走标量回退。

### AES-NI 内建（指针式 v4）

| 内建 | 语义 |
|---|---|
| `aesenc(state, key)` | `state = AESRound(state) XOR key`（就地） |
| `aesenclast(state, key)` | 末轮（无 MixColumns） |
| `aeskeygenassist(dst, key, imm)` | `dst = AESKEYGENASSIST(key, imm8)` |

原生发 SSE `aesenc/aesenclast/aeskeygenassist`；C 用 `target("aes")` 包装的 `__builtin_ia32_aesenc128` 等；VM 拒绝（编译期报错）。AES-128 密钥扩展做一次后，数据轮 `aesenc×9 + aesenclast×1` 即完成单块加密，与软件 AES 逐字节一致（FIPS-197 向量校验和 29）。

### 运行时回退（`if/else`）

```c
if (cpu_has("aes") == 1) {
    aesenc(&state, &rk);      /* AES-NI 路径 */
} else {
    aes_round_software(...);  /* 标量回退（VM / 无 AES 的 CPU） */
}
```

注意：VM 在**编译期**拒绝 AES-NI 内建，因此带 AES-NI 分支的程序只能在 C/x86 上编译；面向 VM 的代码须为纯标量。

### 性能（10 万次链式 AES-128，校验和 185 一致）

**Vatric 内 vs 软件 AES（自家前后对比）**

| 后端 | 软件 AES | Vatric AES-NI | 加速比 |
|---|---:|---:|---:|
| 原生 x86-64（opt3，vs 驻留 xmm） | 345 ms | **2 ms** | ~170x |
| C `-O2` | 100 ms | **4 ms** | ~25x |

**公平对照：AES-NI vs AES-NI（`tests/bench46/c_aes_ni.c`，GCC `<wmmintrin.h>`，`-O2 -maes`，同 workload）**

| 版本 | 100k 耗时 |
|---|---:|
| C AES-NI（`-O2 -maes`，状态驻留 xmm 寄存器） | **2 ms** |
| Vatric AES-NI（C 后端 `-O2`） | 4 ms |
| Vatric AES-NI（原生 x86-64 opt3，**vs 驻留 xmm**） | **2 ms** |

**AES vs 循环级 xmm 驻留（Batch 54）**：原生后端把循环携带的 v4 状态 `vs` 驻留到 xmm（循环前载入、循环后用 `movdqu` 写回），`aesenc/aesenclast` 直接发 `aesenc xmm<vs>, [key]`、`vxor4` 发 `pxor xmm<vs>, [b]`，消除了每轮状态 load/store（及 store-forwarding 延迟，它在串行 aesenc 关键路径上）。结果：原生 AES-NI **5 ms → 2 ms**（追平 C AES-NI 的 2 ms）；1M 迭代 38→14 ms。movdqu 21→11，校验和 185 不变、FIPS-197 KAT 29。驻留仅对"循环体无 call/return、候选 16B 局部（v4 或 `[i64;2]`）在体内只经 aesenc/aesenclast/vxor4/vstore16/vload16 的 `&slot` 访问、且不在循环条件中被读"的干净循环生效；含 call 的循环被保守禁用（`tests/test_aes_loop_boundary.sh` 验证）。`st` 的 store/load 往返保留（`acc` 读 `st[0]` 正确）。

### SHA-NI（已通过 KAT）

`sha256rnds2` / `sha256msg1` / `sha256msg2` 已在三后端实现（native/C 一致、VM 拒绝）。SHA-256 组装已按 OpenSSL/Intel `sha256-x86` 参考实现打通（`tests/fixtures/sha_ni.vatr`，CTest `sha_ni`）：SHA-256("abc") == 软件实现 == 已知摘要。

关键语义（此前卡了两批的坑）：
- 内建 `_mm_sha256rnds2_epu32(a,b,wk)`：**a=(C,D,G,H)、b=(A,B,E,F)**（参数顺序与直觉相反），返回更新后的 (A,B,E,F) 写入 a。
- 寄存器 dword 布局是**逆序**的：STATE0(`ABEF` 参数) dwords=`[F,E,B,A]`、STATE1(`CDGH` 参数) dwords=`[H,G,D,C]`。
- 每组 4 轮：`STATE1=rnds2(STATE1,STATE0,WK0..3)`；再 `STATE0=rnds2(STATE0,STATE1, WK2,WK3)`（即 `shuffle(WK,0x0E)`）。

性能（10 万次链式 SHA-256，校验和 44 一致，同机 Release、中位 15）：软件 native 105ms / C 40ms；SHA-NI（标量 W 调度）native 69ms / C 33ms；SHA-NI（向量化 W 调度，指针式 v4）native 70ms / C 29ms；**SHA-NI（Batch 55：交错 MSG 调度 + xmm 驻留）native ~22ms**（C `-O2` 同源码 ~16ms）。

**Batch 55 提速根因修复（~1.5x → ~2.2x，49ms→22ms）**：之前「指针式 v4 ABI」让每个 `sha256rnds2/msg1/msg2/palignr/paddd` 都 `movdqu` 内存往返，抵消向量化收益。Batch 55 两处修复：(1) 把 SHA-NI 内建纳入 Batch 54 的**循环级 xmm 驻留**——调度窗口 `W0..W3`、运行态 `S0/S1`、每组的 `WK/WK2` 全部常驻 xmm（`movdqa`/`paddd`/`sha256rnds2`/`palignr` 直接寄存器操作，热循环内 **0 条 `movdqu`**）；(2) 把 MSG 调度**交错进轮循环**（OpenSSL 风格），调度延迟被乱序执行藏在串行的 `sha256rnds2` 链之后。W/K 以打包 dword 的 v4 组存储（`Wp[16]/Kp[16]`），每组 `paddd(W0,Kv)` 直接得 WK。反汇编确认热循环只有 `movdqa/paddd/palignr/sha256rnds2`，prologue 一次性载入 10 个 xmm。校验和 44、FIPS-197 KAT 29、native==C。

### 64×64→128 乘法内建 `umulhi`/`umullo`（Batch 56）

`umulhi(a,b)` / `umullo(a,b)` 返回完整无符号 64×64→128 乘积的高/低 64 位。native：`umulhi` 发 `mul rcx`（`rdx:rax`）取 `rdx`，`umullo` 发 `imul rax, rcx`；C：`(unsigned long long)((unsigned __int128)a * (unsigned __int128)b)`（`umulhi` 再 `>> 64`）；VM：拒绝（8 字节标量槽无法建模 128 位）。KAT `tests/fixtures/umul.vatr` 用 Python bigint 参考值校验（含进位进高位的情况），native==C、native 发 `mul rcx`、VM 拒绝（CTest `umul`）。

**RSA 2048-bit modpow（`examples/rsa_bench.vatr`，10 次 m^65537 mod n）**：把 `mulhi` 的 4×32×32 拆分改为 `umulhi`（单条 `mul`）。但实测仅 186→185ms（**~0.5%**）——乘法只占 ~1%。真正瓶颈是 `ult()`（无符号 `<`，在 `mul_full`/`mod_full` 里每次比较一次函数调用、约 9000 万次）：把它改成**无分支单表达式**后被内联（0 次 `call ult`），native **186→133ms（~1.4x，-28.5%）**，校验和 31、native==C==参考实现、VM 拒绝。剩余差距（133 vs C 38ms）是 restoring 长除法（`mod_full`）的代码生成——C 内联+寄存器分配把整个循环优化得更好，再提速需 Montgomery 乘法或完整 GPR RA（另立项）。

### A 阶段：常量下标折叠 + pin 规则修正（Batch 59 / 61）

预验证发现这些内核的热数据是**全局数组**（Blake2b `V`、SHA `K/h`、RSA `PG/R`），已在 `r15` vbase；标量局部 RA 收益极小（实测 `r13` pin 边际价值：RSA +1.5%、SHA 0%、Blake2b **−9%**）。落地两项：

- **常量下标地址折叠（Batch 59）**：全局 8 字节数组的常量下标访存直接发单条 `[r15+disp]`（vbase）或 `[rip+sym+disp]`（其它全局），消除 `mov rax,c; lea rax,[r15+rax*8]` 与写路径的 `addr_slot` 溢出。仅 `stride==8`、非负 `IntLit`、`disp` 适配 i32 时折叠，否则回退。热循环残留 `lea [r15+rax*8]` **75→1**（仅运行期 `M[SIG[..]]`）。**Blake2b 77→57ms（-26%）**，软件 SHA 111→103（-7%），RSA 无回归。
- **pin 规则修正（Batch 61）**：`x_pin_pick` 原按访问次数 pin top-1，Blake2b 会 pin 到主循环计数器 `k`（−9%）。新增 `x_loopcarried_stmt/x_body_loopcarried`：出现在任何 `while`/`for` 条件或步进里的变量是循环归纳变量，**排除** pin；累加器（仅体内赋值、不在条件中）仍可 pin。**Blake2b 57→51ms（-10.5%）**，RSA 133→129（旧 pin 也 pin 到循环变量，纠正后略降），软件 SHA 不变。

**最终（native opt3 vs Vatric-C `-O3`，中位 9）**：Blake2b **51ms**（vs 19，2.7x）、RSA **129ms**（vs 43，3.0x）、软件 SHA **103ms**（vs 40，2.6x）；其余负载 ≈ 追平/领先 C。

**已尝试但回退**：嵌套循环提升（让嵌套循环变量也提到 caller-saved 寄存器）。实现了 `prom_base` 不相交寄存器分配，但 RSA 仅 **-1.5%**（远低于 13% 目标）且 Blake2b **-6% 回归**——因 `mul_full` 有 `mullo/mulhi` 调用不可提升、`mod_full` 的瓶颈是运行期下标数组访存（`R`/`PG`）而非循环计数器。已回退，仅保留 Batch 59/61-Task1。

### 组合挖矿内核（RandomX 风格简化，`tests/bench46/randx_simple_*.vatr`）

64MB scratchpad + 30 万次随机块 churn（`idx = (state[0]^state[1]) % BLOCKS`）+ 每步一次 AES-128 混合。三个变体：

| 版本 | 原语 | native x86-64 | C `-O2` |
|---|---|---:|---:|
| `full` | alloc_huge + prefetch + AES-NI | 93 ms | 71 ms |
| `aesonly` | malloc + 无 prefetch + AES-NI | 102 ms | 84 ms |
| `software` | malloc + 无 prefetch + 软件 AES | 1209 ms | 386 ms |

结论：**AES-NI 是主加速来源**（native 上 ~12x）；huge+prefetch 相对 aesonly 仅小幅收益（本机 `HugePages_Total=0`，`alloc_huge` 走普通 mmap 回退，prefetch 是 hint）。校验和 143 在 native==C 三变体一致。注意：`software` 变体在 VM 上校验和与 native/C 不一致（该组合内核触发了 VM 后端的槽/数组交互限制；纯内存 churn 内核与软件 AES 单独在 VM 上均正确），故该内核以 native/C 为准。

### 相关实现要点

- C prelude 的 `target("aes")` 引号用 `out_ch('"')`（`c_tattr`）发出——自举词法器无 `\"` 转义。
- 向量 typedef 加 `may_alias`，否则 `-O2` 严格别名会误优化 `i64↔vector` 重解释。
- Vatric 无 C 风格前缀强转 `(u64)x`（用 `as` 或省略）；`prefetch`/`alloc_huge` 是内建（无需 `extern`）。

## 标准库（stdlib，Batch 65-69）

纯 Vatric 标准库，通过 `use "<path>";` 引入（Batch 65 实现的 AST 级模块包含）。
路径相对**当前文件**目录解析；支持嵌套 `use`、循环检测（报 `cyclic use`）、
重复 `use` 去重、跨模块同名符号冲突报错（编译期失败）。标准库同时提供**具体类型**
（`SliceByte`/`SliceI64`/`VecInt`/`VecByte`，向后兼容）与**泛型**（`Slice<T>`/`Vec<T>`，
Batch 72）。注意：`var x = f()` 不会从结构体返回值推断类型（须显式写 `SliceByte s = ...`，
Batch 71 修复了 `var x = <结构体返回调用>()` 的推断）。

- `stdlib/slice.vatr`：非拥有切片 `SliceByte{byte* data; u64 len}` / `SliceI64`。
  `slice_byte_len/get/set/slice/from/cstr`，`slice_i64_len/get/set/slice/from`。子切片用 `&data[start]`；越界不检查（调用方负责）。
- `stdlib/string.vatr`：基于 `SliceByte` 的字符串 `str_len/eq/starts_with/cmp/find/concat`。`str_concat` 用 malloc 新建 NUL 结尾缓冲（调用方拥有）。
- `stdlib/vec.vatr`：动态数组 `VecInt{i64* data; u64 len; u64 cap}` / `VecByte`。`vec_int_new/push(容量翻倍扩容)/pop/len/get/free/as_slice`，按地址传（`&v`）。
- `stdlib/file.vatr`：文件 IO（libc）`file_open/close/size/read_all/write_all`。路径为 NUL 结尾 `byte*`，内容为 `SliceByte`（二进制安全）。**仅 native/C**——VM 解释器无文件系统，file IO 不支持 VM。
- 泛型 `Slice<T>{T* data; u64 len}` / `Vec<T>{T* data; u64 len; u64 cap}`（与上面的具体类型并存）：
  `slice_new/len/get/set/sub`、`vec_new/push(翻倍扩容)/pop/len/get/free/as_slice`。
  泛型实参**只能从 `T`/`T*` 形参推断**（从 `Slice<T>`/`Vec<T>` 形参推不出），故：
  - `slice_new(ptr, n)` / `vec_push(&v, x)` 能按实参推断 T；
  - 只有泛型结构体形参的函数须显式 **turbofish**：`slice_get::<i64>(s, 2)`、`vec_new::<i64>(4)`、`vec_push::<byte>(&b, 65)`。
  字面量实参恒推为 `i64`（`as byte` 不支持，用 `::<byte>`）。`[byte; N]` 数组尚不支持（用字符串字面量作 `byte*`）。嵌套泛型（`Vec<Vec<i64>>`）未验证。

示例（写后读回）：

```vatr
use "stdlib/file.vatr";
use "stdlib/string.vatr";
i64 main() {
    SliceByte msg = slice_byte_cstr("hello");
    file_write_all("a.txt", msg);
    SliceByte back = file_read_all("a.txt");
    return str_eq(back, msg);
}
```

自举链 INTACT；CTest 覆盖 `use`/`slice`/`string`/`vec`/`file`。

## 开发快循环（dev_relay.sh）

改 `std/` 后跑完整 `scripts/test_bootstrap.sh` 约 2 分钟（大头是 gcc 编译
1.8MB 自动生成的 C）。日常迭代用**原生路径**的接力自举工具，秒级验证：

```bash
# 首次（或改了 src/*.c、或 std/ 引入了旧 gen1 解析不了的新语法）：
scripts/dev_relay.sh setup        # C 种子 -> mother -> gen1（约 10 秒）

# 每次改 std/ 之后（原生定点验证 + 刷新 gen1）：
scripts/dev_relay.sh step         # gen1 -> gen2 -> 定点(s1.s==s2.s) -> 替换 gen1（约 1 秒）
scripts/dev_relay.sh step --check-only   # 只验证，不替换

# 用 gen1 编译并运行某个 fixture（毫秒级）：
scripts/dev_relay.sh run tests/fixtures/nested_struct.vatr
```

- **快循环 vs CI 守门**：`step` 只验证**原生自举定点**（stage2.s==stage3.s），
  可能"自洽但错误"（与 C 参考不一致）。**合并前必须**再跑
  `scripts/test_bootstrap.sh` + `scripts/test_native_bootstrap.sh`（含 C 种子全链）。
- **回退条件**：`step` 报 "gen1 cannot compile current selfhost"（新语法）或
  "NATIVE FIXED POINT BROKEN"（codegen 语义变化未收敛）→ 跑 `setup` 用 C 种子重建 gen1。
- gen1 / 备份在 `build/relay/`（gitignored）。

## 测试

- `tests/test_lexer.c`、`tests/test_parser.c`、`tests/test_typecheck.c`：单元测试
- `tests/test_e2e.c`：端到端（编译 + 运行 fixture，含 `--relax-types`、`--emit-cuda`、并行原语、VM 后端一致性/安全、性能冒烟、多文件模块防作弊断言）
- 防作弊断言（任务 10）：① `--dump-ast` 嵌套缩进（match < while < if）；② `vec_dyn.vatr` 用 `while` 动态构建 VecInt 1000 元素，`vec_dyn_check.c` 独立计算真值比对；③ `vatrvm --trace` 断言 `NEW_ENUM/GET_PAYLOAD/STORE/LOAD` 且 SP 波动；④ `module/main.vatr` 跨模块（types.vatr + math.vatr）AOT/VM 比对。
- 任务 11（dogfooding）：`lexer.vatr`（纯 Vatric 词法分析器，fopen/fread 读源文件 + Arena 存 lexeme + 手写 VecToken）编译后跑 `sample.vatr`，断言输出含 `IDENT(main)`/`NUMBER(42)`/`KEYWORD(var)`。
- 任务 12（语言自我完善）：`char_break.vatr`（字符字面量 + break/continue）、`enum_firstclass.vatr`（枚举作字段/数组元素 + `==` 比较 + 自引用结构体）、`relax_binary.vatr`（`--relax-types` 下 u8 数组元素与 i64 无缝运算，严格模式拒绝）。
- 任务 14（自举代码生成）：`std/codegen/main.vatr` 编译 `var a = 1 + 2 * 3; return a;` 为 `.vatbc`，`vatrvm` 执行退出码 7；另断言 `while` 求和 0+1+2+3+4=10、`if/else` 取 max(3,7)=7（验证跳转回填正确）。
- 任务 15（多函数 + break/continue）：`std/codegen` 编译 3 函数（add/mul/main 互调）+ `while`+`break` 提前退出 + `continue` 的程序，`vatrvm` 执行退出码 20。
- 随机防作弊（`rand_*.vatr`）：5 个随机生成的多特性程序（算术/比较、嵌套 while + continue、多函数 + break、struct + enum + match、位运算），每个在 AOT 与 VM 双后端断言退出码一致且等于手算真值（11 / 206 / 39 / 32 / 179），覆盖嵌套控制流且与初始 fixture 值/结构不同。

- `tests/test_five_paths.sh`（v1.2.0）：五路径语义一致性——母编译器→C→gcc / 原生→C→gcc / 原生→x86-64→as+gcc / C 种子→VM→vatrvm / 原生→VM→vatrvm，断言同一 fixture 的退出码完全一致（`enum_match` / `rand_nest_loop`）。
- `tests/test_consts.sh` / `test_array_lit.sh` / `test_globals.sh` / `test_memory_hard.sh`（Batch 23-24，自举编译器三后端一致性）：顶层 `const` → 42；局部数组字面量 → 157；全局计数器 + 全局数组 → 48；1 MB 内存硬内核 → 96。（LLVM 引导种子不解析顶层数组全局，故这四个走自举编译器的原生 / C / VM 三后端。）
- `scripts/test_native_bootstrap.sh`（Batch 25，原生三阶段自举）：原生后端独立自举，`stage2.s == stage3.s` 字节一致，stage2 编译 `enum_match`(159) / `rand_nest_loop`(206) / `memory_hard`(96) 全部正确。
- `tests/test_blake2b.sh`（Batch 26，纯 Vatric 密码学）：BLAKE2b-256 的 `"abc"` / `""` 摘要在原生 / C / VM 三后端与 Python 一致（`115 ^ 157 = 238`）。
- `tests/test_aes.sh`（Batch 26，纯 Vatric 密码学）：AES-128 的 FIPS-197 向量密文在三后端一致（`29`）。
- `tests/test_cpu_has.sh` / `test_aes_ni.sh` / `test_aes_fallback.sh`（Batch 45，挖矿原语）：`cpu_has("aes"|"sha")` 原生==C、VM=0；AES-NI 内建加密 FIPS-197 向量 == 软件 AES（校验和 29，native==C，VM 拒绝）；`cpu_has` 门控回退（if/else）两路径一致（29）。
- `tests/test_sha_ni.sh`（Batch 47，SHA-NI）：SHA-256("abc") 经 `sha256rnds2` 与软件实现一致且等于已知摘要（191 = 摘要首字节 0xbf），native==C，VM 拒绝。

运行：`ctest --test-dir build`
