# Vatric

挖矿负载自举语言 Vatric：一个从词法/语法/类型检查到 LLVM 后端（C11、LLVM-C API）的完整编译器。

## 构建

依赖：`llvm-config-14`（头文件 `/usr/lib/llvm-14/include`、库 `-lLLVM-14`）、C11、CMake。

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build   # 运行全部测试
```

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

```
# strict: 报错（i32 变量不能隐式赋给 u64）
i32 x = 5; u64 y = x;

# relax: 通过，y 被扩展为 u64
vatricc file.vatr --relax-types -o exe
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
- 支持：数值/字符串字面量、`let/var/const`、`if/else`、`while`、`for`（编译期转为 `if`+`JMP`）、函数调用（含递归）、整数/浮点算术与比较、指针解引用/取址、FFI（`puts`/`malloc`/`free`/`__vatr_print`）、带载荷枚举与模式匹配。
- 暂不支持：struct、数组、`parallel_for/spawn/sync`、GPU kernel —— 编译期报 `VM backend not supported yet`。
- 运行时安全：除 0、栈溢出、调用深度超限、非法 Opcode、越界跳转、指针越界/悬垂解引用均打印 `VM Runtime Error` 并退出，绝不触发宿主机 SEGV。
- 与 LLVM 后端一致性：同一程序在两个后端的退出码一致（e2e 校验）。
- FFI 限制：VM 后端的 FFI 仅支持内建注册的 C 函数（如 `puts`、`malloc`、`free`），暂不支持动态链接库（`dlopen`/`dlsym`）。

## 测试

- `tests/test_lexer.c`、`tests/test_parser.c`、`tests/test_typecheck.c`：单元测试
- `tests/test_e2e.c`：端到端（编译 + 运行 fixture，含 `--relax-types`、`--emit-cuda`、并行原语、VM 后端一致性/安全、性能冒烟）

运行：`ctest --test-dir build`
