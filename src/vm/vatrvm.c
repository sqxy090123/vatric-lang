/*
 * vatrvm -- a 64-bit stack-machine interpreter for Vatric bytecode (.vatbc).
 * See include/vatr_bc.h for the code format and include/vatr_vm.h for the API.
 *
 * Safety contract: the interpreter validates every instruction against the
 * module bounds before use. It never dereferences an out-of-range pointer,
 * never underflows/overflows the value stack, never exceeds the call depth,
 * and never divides by zero. Any violation produces a "VM Runtime Error"
 * diagnostic through VatrError and a non-zero return, rather than a host SEGV.
 *
 * Value representation: every stack slot and local is a single uint64_t.
 * Integers are 64-bit (sign-extended for I64, zero-extended for U64);
 * floats are IEEE-754 doubles carried in the low 64 bits; strings are
 * pointers into the module's string blob.
 */

#include "vatr_vm.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Little-endian readers with bounds checking                          */
/* ------------------------------------------------------------------ */

static int rd_u8(const uint8_t *p, size_t len, size_t *off, uint8_t *out) {
    if (*off + 1 > len) return -1;
    *out = p[*off];
    *off += 1;
    return 0;
}

/* Little-endian 16-bit operand (LOAD/STORE/ADDR slot, version 2+). */
static int rd_u16(const uint8_t *p, size_t len, size_t *off, uint16_t *out) {
    if (*off + 2 > len) return -1;
    *out = (uint16_t)((uint16_t)p[*off] | ((uint16_t)p[*off + 1] << 8));
    *off += 2;
    return 0;
}

static int rd_u32(const uint8_t *p, size_t len, size_t *off, uint32_t *out) {
    if (*off + 4 > len) return -1;
    *out = (uint32_t)p[*off] | ((uint32_t)p[*off + 1] << 8) |
           ((uint32_t)p[*off + 2] << 16) | ((uint32_t)p[*off + 3] << 24);
    *off += 4;
    return 0;
}

static int rd_s32(const uint8_t *p, size_t len, size_t *off, int32_t *out) {
    uint32_t u;
    if (rd_u32(p, len, off, &u)) return -1;
    *out = (int32_t)u;
    return 0;
}

static int rd_u64(const uint8_t *p, size_t len, size_t *off, uint64_t *out) {
    if (*off + 8 > len) return -1;
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | p[*off + i];
    *out = v;
    *off += 8;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Loading                                                             */
/* ------------------------------------------------------------------ */

static int load_err(VatrError *err, const char *fmt, ...) {
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0, "%s", msg);
    return -1;
}

int vatr_vm_load(const char *path, VatrVm *vm, VatrError *err) {
    memset(vm, 0, sizeof(*vm));

    FILE *f = fopen(path, "rb");
    if (!f) return load_err(err, "VM: cannot open '%s'", path);
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return load_err(err, "VM: seek failed"); }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return load_err(err, "VM: tell failed"); }
    rewind(f);
    if (sz == 0) { fclose(f); return load_err(err, "VM: empty bytecode"); }

    vm->data = (uint8_t *)malloc((size_t)sz);
    if (!vm->data) { fclose(f); return load_err(err, "VM: out of memory"); }
    size_t got = fread(vm->data, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(vm->data); vm->data = NULL;
        return load_err(err, "VM: short read on '%s'", path);
    }
    vm->len = (size_t)sz;

    const uint8_t *p = vm->data;
    size_t n = vm->len;

    /* magic(4) + version(1) + endian(1) + reserved(u32) => n_consts at 10 */
    if (n < 10) goto malformed;
    if (p[0] != VATR_BC_MAGIC0 || p[1] != VATR_BC_MAGIC1 ||
        p[2] != VATR_BC_MAGIC2 || p[3] != VATR_BC_MAGIC3)
        return load_err(err, "VM: bad magic (not a .vatbc module)");
    if (p[4] != VATR_BC_VERSION)
        return load_err(err, "VM: unsupported version %u", (unsigned)p[4]);
    (void)p[5]; /* endian marker: 0 = little-endian */
    size_t off = 10;

    /* constant pool */
    uint32_t n_consts;
    if (rd_u32(p, n, &off, &n_consts)) goto malformed;
    if (n_consts > (uint32_t)((n - off) / 9)) goto malformed;
    vm->consts = (VatrBcConst *)calloc(n_consts ? n_consts : 1,
                                       sizeof(VatrBcConst));
    if (!vm->consts) { goto oom; }
    vm->n_consts = n_consts;
    for (uint32_t i = 0; i < n_consts; i++) {
        if (rd_u8(p, n, &off, &vm->consts[i].tag)) goto malformed;
        if (rd_u64(p, n, &off, &vm->consts[i].bits)) goto malformed;
    }

    /* string blob */
    uint32_t str_len;
    if (rd_u32(p, n, &off, &str_len)) goto malformed;
    if (off + str_len > n) goto malformed;
    vm->str_blob = (uint8_t *)p + off;
    vm->str_len = str_len;
    off += str_len;

    /* code blob */
    uint32_t code_len;
    if (rd_u32(p, n, &off, &code_len)) goto malformed;
    if (off + code_len > n) goto malformed;
    vm->code = (uint8_t *)p + off;
    vm->code_len = code_len;
    off += code_len;

    /* function table */
    uint32_t n_funcs;
    if (rd_u32(p, n, &off, &n_funcs)) goto malformed;
    if (n_funcs == 0) goto malformed;
    vm->funcs = (VatrBcFunc *)calloc(n_funcs, sizeof(VatrBcFunc));
    if (!vm->funcs) goto oom;
    vm->n_funcs = n_funcs;
    for (uint32_t i = 0; i < n_funcs; i++) {
        VatrBcFunc *f = &vm->funcs[i];
        if (rd_u32(p, n, &off, &f->code_offset)) goto malformed;
        if (rd_u8(p, n, &off, &f->n_params)) goto malformed;
        if (rd_u8(p, n, &off, &f->ret_type)) goto malformed;
        uint32_t n_locals;
        if (rd_u32(p, n, &off, &n_locals)) goto malformed;
        if (n_locals > 65535) goto malformed;
        f->n_locals = (uint16_t)n_locals;
        if (f->n_locals < f->n_params) goto malformed;
        if (f->n_params > 0) {
            if (off + f->n_params > n) goto malformed;
            f->param_types = (uint8_t *)p + off;
            off += f->n_params;
        }
        if (rd_u32(p, n, &off, &f->code_len)) goto malformed;
        if ((uint64_t)f->code_offset + f->code_len > vm->code_len)
            goto malformed;
    }

    /* entry */
    if (rd_u32(p, n, &off, &vm->entry)) goto malformed;
    if (vm->entry >= n_funcs) goto malformed;

    return 0;

malformed:
    vatr_vm_free(vm);
    return load_err(err, "VM: malformed bytecode");
oom:
    vatr_vm_free(vm);
    return load_err(err, "VM: out of memory");
}

void vatr_vm_free(VatrVm *vm) {
    if (!vm) return;
    free(vm->data);
    free(vm->consts);
    free(vm->funcs);
    memset(vm, 0, sizeof(*vm));
}

/* ------------------------------------------------------------------ */
/* Interpreter                                                         */
/* ------------------------------------------------------------------ */

/* A contiguous region of valid VM-addressable memory. Every pointer the
 * interpreter dereferences must lie inside one of these regions: the module's
 * string blob, the value stack, and each malloc'd block. Dereferencing outside
 * every region is a runtime error (never a host SEGV). */
 typedef struct {
     uintptr_t base;
     size_t size;
     int heap_owned;   /* 1 = malloc'd block (free-able); 0 = interpreter-owned
                        * (value stack / string blob) -- native_free must never
                        * release these, or it frees memory still in use. */
 } Region;

static int vm_rt_err(VatrError *err, uint64_t *stack, Region *regs,
                     const char *fmt, ...) {
    char msg[256];
    va_list va;
    va_start(va, fmt);
    vsnprintf(msg, sizeof(msg), fmt, va);
    va_end(va);
    free(stack);
    free(regs);
    vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0, "VM Runtime Error: %s", msg);
    return 1;
}

typedef struct {
    uint32_t base;    /* stack index of this frame's first local */
    uint32_t func;    /* function index */
    uint32_t ret_pc;  /* resume pc in the caller (code blob offset) */
} VmFrame;

static const char *op_name(uint8_t op) {
    switch (op) {
    case VBC_OP_HALT: return "HALT";
    case VBC_OP_NOP: return "NOP";
    case VBC_OP_PUSH_I64: return "PUSH_I64";
    case VBC_OP_PUSH_U64: return "PUSH_U64";
    case VBC_OP_PUSH_F64: return "PUSH_F64";
    case VBC_OP_PUSH_STR: return "PUSH_STR";
    case VBC_OP_LOAD: return "LOAD";
    case VBC_OP_STORE: return "STORE";
    case VBC_OP_DUP: return "DUP";
    case VBC_OP_POP: return "POP";
    case VBC_OP_ADD: return "ADD";
    case VBC_OP_SUB: return "SUB";
    case VBC_OP_MUL: return "MUL";
    case VBC_OP_IDIV: return "IDIV";
    case VBC_OP_UDIV: return "UDIV";
    case VBC_OP_IMOD: return "IMOD";
    case VBC_OP_UMOD: return "UMOD";
    case VBC_OP_EQ: return "EQ";
    case VBC_OP_NE: return "NE";
    case VBC_OP_ILT: return "ILT";
    case VBC_OP_ILE: return "ILE";
    case VBC_OP_IGT: return "IGT";
    case VBC_OP_IGE: return "IGE";
    case VBC_OP_SHL: return "SHL";
    case VBC_OP_SHR: return "SHR";
    case VBC_OP_USHR: return "USHR";
    case VBC_OP_BITAND: return "BITAND";
    case VBC_OP_IXOR: return "IXOR";
    case VBC_OP_IOR: return "IOR";
    case VBC_OP_GLOAD: return "GLOAD";
    case VBC_OP_GSTORE: return "GSTORE";
    case VBC_OP_I2F: return "I2F";
    case VBC_OP_F2I: return "F2I";
    case VBC_OP_FEQ: return "FEQ";
    case VBC_OP_NEG: return "NEG";
    case VBC_OP_BITNOT: return "BITNOT";
    case VBC_OP_LOGNOT: return "LOGNOT";
    case VBC_OP_ULT: return "ULT";
    case VBC_OP_ULE: return "ULE";
    case VBC_OP_UGT: return "UGT";
    case VBC_OP_UGE: return "UGE";
    case VBC_OP_FADD: return "FADD";
    case VBC_OP_FSUB: return "FSUB";
    case VBC_OP_FMUL: return "FMUL";
    case VBC_OP_FDIV: return "FDIV";
    case VBC_OP_FLT: return "FLT";
    case VBC_OP_FLE: return "FLE";
    case VBC_OP_FGT: return "FGT";
    case VBC_OP_FGE: return "FGE";
    case VBC_OP_JMP: return "JMP";
    case VBC_OP_JZ: return "JZ";
    case VBC_OP_JNZ: return "JNZ";
    case VBC_OP_CALL: return "CALL";
    case VBC_OP_CALL_INDIRECT: return "CALL_INDIRECT";
    case VBC_OP_RET: return "RET";
    case VBC_OP_RETV: return "RETV";
    case VBC_OP_ADDR: return "ADDR";
    case VBC_OP_DEREF: return "DEREF";
    case VBC_OP_STOREF: return "STOREF";
    case VBC_OP_BOUNDS_CHECK: return "BOUNDS_CHECK";
    case VBC_OP_CALL_NATIVE: return "CALL_NATIVE";
    case VBC_OP_NEW_ENUM: return "NEW_ENUM";
    case VBC_OP_GET_TAG: return "GET_TAG";
    case VBC_OP_GET_PAYLOAD: return "GET_PAYLOAD";
    default: return "?";
    }
}

static double f2d(uint64_t b) { double d; memcpy(&d, &b, 8); return d; }
static uint64_t d2f(double d) { uint64_t b; memcpy(&b, &d, 8); return b; }

/* ------------------------------------------------------------------ */
/* FFI: allocation registry + registered C natives                      */
/* ------------------------------------------------------------------ */

typedef struct {
    Region *regs;
    size_t nregs, cap;
    const uint8_t *str_blob;
    size_t str_len;
    VatrError *err;
    int failed;
} NativeCtx;

static int reg_contains(const NativeCtx *ctx, uintptr_t p, size_t sz) {
    for (size_t i = 0; i < ctx->nregs; i++) {
        const Region *r = &ctx->regs[i];
        /* Overflow-safe containment: never compute p + sz (a crafted high p
         * can wrap it back into range). Instead require the whole [p, p+sz)
         * span to sit below the region end via subtraction. */
        if (p >= r->base && p < r->base + r->size &&
            sz <= (r->base + r->size) - p) return 1;
    }
    return 0;
}

static int reg_add(NativeCtx *ctx, uintptr_t base, size_t size, int heap_owned) {
    if (ctx->nregs == ctx->cap) {
        size_t nc = ctx->cap ? ctx->cap * 2 : 8;
        Region *nr = (Region *)realloc(ctx->regs, nc * sizeof(Region));
        if (!nr) return -1;
        ctx->regs = nr;
        ctx->cap = nc;
    }
    ctx->regs[ctx->nregs].base = base;
    ctx->regs[ctx->nregs].size = size;
    ctx->regs[ctx->nregs].heap_owned = heap_owned;
    ctx->nregs++;
    return 0;
}

static void reg_remove(NativeCtx *ctx, uintptr_t base) {
    for (size_t i = 0; i < ctx->nregs; i++) {
        if (ctx->regs[i].base == base) {
            memmove(&ctx->regs[i], &ctx->regs[i + 1],
                    (ctx->nregs - i - 1) * sizeof(Region));
            ctx->nregs--;
            return;
        }
    }
}

typedef uint64_t (*VatrNativeFn)(NativeCtx *ctx, uint64_t *args, int nargs);

/* Validate that p points at a NUL-terminated string lying wholly inside a
 * registered region. Returns the string length (excluding NUL) via *out_len on
 * success. This keeps the NUL scan bounded so a non-terminated pointer can't
 * walk off the region (and confirms the whole string is in-bounds before any
 * fputs/puts touches it). */
static int native_string_ok(const NativeCtx *ctx, uintptr_t p, size_t *out_len) {
    for (size_t i = 0; i < ctx->nregs; i++) {
        const Region *r = &ctx->regs[i];
        if (p >= r->base && p < r->base + r->size) {
            size_t max = (r->base + r->size) - p;   /* bytes from p to region end */
            const unsigned char *s = (const unsigned char *)p;
            size_t n = 0;
            /* Bounded NUL scan: never read past the region end. */
            while (n < max && s[n] != 0) n++;
            if (n == max) return 0;   /* no NUL terminator within the region */
            *out_len = n;
            return 1;
        }
    }
    return 0;
}

/* __vatr_print(byte*) / puts(byte*): print the NUL-terminated string. The
 * pointer comes from untrusted bytecode, so it must be validated against the
 * registered regions before any dereference (the VM's safety contract: never
 * SEGV on malicious bytecode). */
static uint64_t native_print(NativeCtx *ctx, uint64_t *args, int nargs) {
    size_t slen;
    if (nargs < 1 || args[0] == 0 ||
        !native_string_ok(ctx, (uintptr_t)args[0], &slen)) {
        vatr_error_set(ctx->err, VATR_ERR_CODEGEN, 0, 0,
                       "VM Runtime Error: string pointer out of bounds");
        ctx->failed = 1;
        return 0;
    }
    fwrite((const void *)(uintptr_t)args[0], 1, slen, stdout);
    fputc('\n', stdout);
    return 0;
}
static uint64_t native_puts(NativeCtx *ctx, uint64_t *args, int nargs) {
    size_t slen;
    if (nargs < 1 || args[0] == 0 ||
        !native_string_ok(ctx, (uintptr_t)args[0], &slen)) {
        vatr_error_set(ctx->err, VATR_ERR_CODEGEN, 0, 0,
                       "VM Runtime Error: string pointer out of bounds");
        ctx->failed = 1;
        return 0;
    }
    fwrite((const void *)(uintptr_t)args[0], 1, slen, stdout);
    fputc('\n', stdout);
    return 0;
}
static uint64_t native_malloc(NativeCtx *ctx, uint64_t *args, int nargs) {
    if (nargs < 1) return 0;
    size_t sz = (size_t)args[0];
    void *p = malloc(sz);
    if (!p) {
        vatr_error_set(ctx->err, VATR_ERR_CODEGEN, 0, 0,
                       "VM Runtime Error: malloc(%zu) returned NULL", sz);
        ctx->failed = 1;
        return 0;
    }
    reg_add(ctx, (uintptr_t)p, sz, 1);
    return (uint64_t)(uintptr_t)p;
}
static uint64_t native_free(NativeCtx *ctx, uint64_t *args, int nargs) {
    if (nargs < 1 || args[0] == 0) return 0;
    uintptr_t p = (uintptr_t)args[0];
    int found = 0;
    /* Only a malloc'd (heap-owned) block may be freed. Reject the interpreter's
     * own regions (value stack, string blob): freeing those causes UAF and
     * double-free of memory the interpreter is still using. */
    for (size_t i = 0; i < ctx->nregs; i++)
        if (ctx->regs[i].base == p) { found = ctx->regs[i].heap_owned; break; }
    if (!found) {
        vatr_error_set(ctx->err, VATR_ERR_CODEGEN, 0, 0,
                       "VM Runtime Error: free of invalid or non-heap pointer");
        ctx->failed = 1;
        return 0;
    }
    reg_remove(ctx, p);
    free((void *)p);
    return 0;
}

static const VatrNativeFn kNatives[] = {
    [VATR_NATIVE_PRINT] = native_print,
    [VATR_NATIVE_PUTS] = native_puts,
    [VATR_NATIVE_MALLOC] = native_malloc,
    [VATR_NATIVE_FREE] = native_free,
};
#define VATR_NATIVE_COUNT (sizeof(kNatives) / sizeof(kNatives[0]))

int vatr_vm_run(const VatrVm *vm, int trace, int pargc, char **pargv,
                int64_t *ret, VatrError *err) {
    uint64_t *stack = (uint64_t *)malloc(VM_STACK_CAP * sizeof(uint64_t));
    if (!stack) return load_err(err, "VM: out of memory");
    /* Global-variable segment: fixed capacity (GLOAD/GSTORE use a u8 index, so
     * at most 256 globals), zero-filled -- a global without an initializer
     * reads as 0. Lives for the whole program run, outside any frame. */
    uint64_t *globals = (uint64_t *)calloc(VM_GLOBAL_CAP, sizeof(uint64_t));
    if (!globals) return load_err(err, "VM: out of memory for globals");
    size_t sp = 0;
    VmFrame frames[VM_DEPTH_CAP];
    uint32_t fc = 0;

    const VatrBcFunc *entryf = &vm->funcs[vm->entry];
    for (uint32_t i = 0; i < entryf->n_locals; i++) stack[sp++] = 0;
    /* Batch 96: pass argc/argv to `main(i64 argc, byte** argv)`. argv is an
     * array of host pointers to the host C strings (which outlive the run) --
     * the same address space the VM already uses for malloc'd data. argv[0] is
     * the module path, matching C/native. */
    int vargc = (pargc < 0) ? 0 : pargc;
    uint64_t *argv_arr = NULL;
    if (entryf->n_params >= 1) { stack[0] = (uint64_t)vargc; }
    if (entryf->n_params >= 2) {
        argv_arr = (uint64_t *)malloc(sizeof(uint64_t) * ((size_t)vargc + 1));
        if (!argv_arr) { free(stack); return 1; }
        for (int i = 0; i < vargc; i++) argv_arr[i] = (uint64_t)(uintptr_t)pargv[i];
        argv_arr[vargc] = 0;
        stack[1] = (uint64_t)(uintptr_t)argv_arr;
    }
    frames[fc].base = 0;
    frames[fc].func = vm->entry;
    frames[fc].ret_pc = 0;
    fc = 1;

    uint32_t pc = entryf->code_offset;
    const uint8_t *code = vm->code;
    const uint32_t code_len = vm->code_len;

    /* Native FFI context. Register the two interpreter-owned memory regions the
     * program may legally dereference: the module's string blob and the value
     * stack itself (so `&x`/`*p` round-trips stay valid). malloc'd blocks are
     * added/removed by the malloc/free natives. */
    NativeCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.str_blob = vm->str_blob;
    ctx.str_len = vm->str_len;
    ctx.err = err;
    reg_add(&ctx, (uintptr_t)vm->str_blob, vm->str_len, 0);
    reg_add(&ctx, (uintptr_t)stack, VM_STACK_CAP * sizeof(uint64_t), 0);
    /* Batch 96: register the argv array + its strings so `argv[i][j]` derefs
     * pass the bounds check. Not heap_owned (the VM must not free() them). */
    if (argv_arr != NULL) {
        reg_add(&ctx, (uintptr_t)argv_arr, sizeof(uint64_t) * ((size_t)vargc + 1), 0);
        for (int i = 0; i < vargc; i++) {
            reg_add(&ctx, (uintptr_t)pargv[i], strlen(pargv[i]) + 1, 0);
        }
    }

    /* helper macro: report a runtime error and unwind (never returns) */
#define VM_FAIL(...) return vm_rt_err(err, stack, ctx.regs, __VA_ARGS__)

#define PUSH(v)                                                          \
    do {                                                                 \
        if (sp >= VM_STACK_CAP) VM_FAIL("stack overflow");              \
        stack[sp++] = (uint64_t)(v);                                     \
    } while (0)

#define POP1(dst)                                                        \
    do {                                                                 \
        if (sp < 1) VM_FAIL("stack underflow");                         \
        dst = stack[--sp];                                               \
    } while (0)

#define POP2(a, b)                                                       \
    do {                                                                 \
        if (sp < 2) VM_FAIL("stack underflow");                         \
        b = stack[--sp];                                                 \
        a = stack[--sp];                                                 \
    } while (0)

#define PC_IN_BOUNDS(pp) ((pp) < code_len)

    for (;;) {
        if (!PC_IN_BOUNDS(pc)) VM_FAIL("program counter out of bounds (0x%X)", pc);

        uint8_t op = code[pc];
        if (trace)
            fprintf(stderr, "[PC: 0x%04X] Opcode: %s, SP: %u\n",
                    (unsigned)pc, op_name(op), (unsigned)sp);

        switch (op) {
        case VBC_OP_HALT: goto halt;

        case VBC_OP_NOP: pc += 1; break;

        case VBC_OP_PUSH_I64: {
            uint64_t v;
            size_t o = pc + 1;
            if (rd_u64(code, code_len, &o, &v)) VM_FAIL("truncated PUSH_I64");
            PUSH(v);
            pc += 9;
            break;
        }
        case VBC_OP_PUSH_U64: {
            uint64_t v;
            size_t o = pc + 1;
            if (rd_u64(code, code_len, &o, &v)) VM_FAIL("truncated PUSH_U64");
            PUSH(v);
            pc += 9;
            break;
        }
        case VBC_OP_PUSH_F64: {
            uint64_t v;
            size_t o = pc + 1;
            if (rd_u64(code, code_len, &o, &v)) VM_FAIL("truncated PUSH_F64");
            PUSH(v);
            pc += 9;
            break;
        }
        case VBC_OP_PUSH_STR: {
            uint32_t ci;
            size_t o = pc + 1;
            if (rd_u32(code, code_len, &o, &ci)) VM_FAIL("truncated PUSH_STR");
            if (ci >= vm->n_consts) VM_FAIL("constant index out of range");
            if (vm->consts[ci].tag != VBC_T_STR)
                VM_FAIL("PUSH_STR on non-string constant");
            uint64_t so = vm->consts[ci].bits;
            if (so >= vm->str_len) VM_FAIL("string offset out of range");
            PUSH((uint64_t)(uintptr_t)(vm->str_blob + so));
            pc += 5;
            break;
        }

        case VBC_OP_LOAD: {
            uint16_t slot;
            size_t o = pc + 1;
            if (rd_u16(code, code_len, &o, &slot)) VM_FAIL("truncated LOAD");
            uint32_t base = frames[fc - 1].base;
            uint32_t n_loc = vm->funcs[frames[fc - 1].func].n_locals;
            if ((uint32_t)slot >= n_loc) VM_FAIL("local slot %u out of range", slot);
            PUSH(stack[base + slot]);
            pc += 3;
            break;
        }
        case VBC_OP_STORE: {
            uint16_t slot;
            size_t o = pc + 1;
            if (rd_u16(code, code_len, &o, &slot)) VM_FAIL("truncated STORE");
            uint32_t base = frames[fc - 1].base;
            uint32_t n_loc = vm->funcs[frames[fc - 1].func].n_locals;
            if ((uint32_t)slot >= n_loc) VM_FAIL("local slot %u out of range", slot);
            uint64_t v; POP1(v);
            stack[base + slot] = v;
            pc += 3;
            break;
        }

        case VBC_OP_DUP: {
            uint64_t a; POP1(a);
            PUSH(a); PUSH(a);
            pc += 1;
            break;
        }
        case VBC_OP_POP: { uint64_t d; POP1(d); (void)d; pc += 1; break; }

        case VBC_OP_ADD: { uint64_t a, b; POP2(a, b); PUSH(a + b); pc += 1; break; }
        case VBC_OP_SUB: { uint64_t a, b; POP2(a, b); PUSH(a - b); pc += 1; break; }
        case VBC_OP_MUL: { uint64_t a, b; POP2(a, b); PUSH(a * b); pc += 1; break; }
        case VBC_OP_IDIV: {
            uint64_t a, b; POP2(a, b);
            if ((int64_t)b == 0) VM_FAIL("integer division by zero");
            PUSH((uint64_t)((int64_t)a / (int64_t)b));
            pc += 1; break;
        }
        case VBC_OP_UDIV: {
            uint64_t a, b; POP2(a, b);
            if (b == 0) VM_FAIL("unsigned division by zero");
            PUSH(a / b); pc += 1; break;
        }
        case VBC_OP_IMOD: {
            uint64_t a, b; POP2(a, b);
            if ((int64_t)b == 0) VM_FAIL("integer modulo by zero");
            PUSH((uint64_t)((int64_t)a % (int64_t)b));
            pc += 1; break;
        }
        case VBC_OP_UMOD: {
            uint64_t a, b; POP2(a, b);
            if (b == 0) VM_FAIL("unsigned modulo by zero");
            PUSH(a % b); pc += 1; break;
        }

        case VBC_OP_EQ: { uint64_t a, b; POP2(a, b); PUSH(a == b); pc += 1; break; }
        case VBC_OP_NE: { uint64_t a, b; POP2(a, b); PUSH(a != b); pc += 1; break; }
        case VBC_OP_ILT: { uint64_t a, b; POP2(a, b); PUSH((int64_t)a < (int64_t)b); pc += 1; break; }
        case VBC_OP_ILE: { uint64_t a, b; POP2(a, b); PUSH((int64_t)a <= (int64_t)b); pc += 1; break; }
        case VBC_OP_IGT: { uint64_t a, b; POP2(a, b); PUSH((int64_t)a > (int64_t)b); pc += 1; break; }
        case VBC_OP_IGE: { uint64_t a, b; POP2(a, b); PUSH((int64_t)a >= (int64_t)b); pc += 1; break; }
        /* Shifts treat the value as signed i64 and mask the shift amount to
         * 64 (b & 63) so both backends agree and C's `b >= 64` UB is avoided.
         * SHR is arithmetic (sign-extending) to match VM/C semantics; SHL
         * truncates to 64 bits. */
        case VBC_OP_SHL: { uint64_t a, b; POP2(a, b); PUSH((int64_t)a << (b & 63)); pc += 1; break; }
        case VBC_OP_SHR: { uint64_t a, b; POP2(a, b); PUSH((int64_t)a >> (b & 63)); pc += 1; break; }
        /* Logical right shift: unsigned value, zero-fill (u64/u32/u8). */
        case VBC_OP_USHR: { uint64_t a, b; POP2(a, b); PUSH(a >> (b & 63)); pc += 1; break; }
        case VBC_OP_BITAND: { uint64_t a, b; POP2(a, b); PUSH(a & b); pc += 1; break; }
        case VBC_OP_IXOR: { uint64_t a, b; POP2(a, b); PUSH(a ^ b); pc += 1; break; }
        case VBC_OP_IOR: { uint64_t a, b; POP2(a, b); PUSH(a | b); pc += 1; break; }
        case VBC_OP_GLOAD: {
            size_t o = pc + 1;
            uint8_t idx;
            if (rd_u8(code, code_len, &o, &idx)) VM_FAIL("truncated GLOAD");
            PUSH(globals[idx]);
            pc += 2;
            break;
        }
        case VBC_OP_GSTORE: {
            size_t o = pc + 1;
            uint8_t idx;
            if (rd_u8(code, code_len, &o, &idx)) VM_FAIL("truncated GSTORE");
            uint64_t v; POP1(v);
            globals[idx] = v;
            pc += 2;
            break;
        }
        case VBC_OP_NEG: { uint64_t a; POP1(a); PUSH((uint64_t)(-(int64_t)a)); pc += 1; break; }
        case VBC_OP_BITNOT: { uint64_t a; POP1(a); PUSH(~a); pc += 1; break; }
        case VBC_OP_LOGNOT: { uint64_t a; POP1(a); PUSH(a == 0 ? 1 : 0); pc += 1; break; }
        case VBC_OP_ULT: { uint64_t a, b; POP2(a, b); PUSH(a < b); pc += 1; break; }
        case VBC_OP_ULE: { uint64_t a, b; POP2(a, b); PUSH(a <= b); pc += 1; break; }
        case VBC_OP_UGT: { uint64_t a, b; POP2(a, b); PUSH(a > b); pc += 1; break; }
        case VBC_OP_UGE: { uint64_t a, b; POP2(a, b); PUSH(a >= b); pc += 1; break; }

        case VBC_OP_FADD: { uint64_t a, b; POP2(a, b); PUSH(d2f(f2d(a) + f2d(b))); pc += 1; break; }
        case VBC_OP_FSUB: { uint64_t a, b; POP2(a, b); PUSH(d2f(f2d(a) - f2d(b))); pc += 1; break; }
        case VBC_OP_FMUL: { uint64_t a, b; POP2(a, b); PUSH(d2f(f2d(a) * f2d(b))); pc += 1; break; }
        case VBC_OP_FDIV: {
            uint64_t a, b; POP2(a, b);
            double db = f2d(b);
            if (db == 0.0) VM_FAIL("floating division by zero");
            PUSH(d2f(f2d(a) / db)); pc += 1; break;
        }
        case VBC_OP_FLT: { uint64_t a, b; POP2(a, b); PUSH(f2d(a) < f2d(b)); pc += 1; break; }
        case VBC_OP_FLE: { uint64_t a, b; POP2(a, b); PUSH(f2d(a) <= f2d(b)); pc += 1; break; }
        case VBC_OP_FGT: { uint64_t a, b; POP2(a, b); PUSH(f2d(a) > f2d(b)); pc += 1; break; }
        case VBC_OP_FGE: { uint64_t a, b; POP2(a, b); PUSH(f2d(a) >= f2d(b)); pc += 1; break; }
        /* Float<->int conversions, bit-exact via f2d/d2f (memcpy, no aliasing). */
        case VBC_OP_I2F: { uint64_t a; POP1(a); PUSH(d2f((double)(int64_t)a)); pc += 1; break; }
        case VBC_OP_F2I: { uint64_t a; POP1(a); PUSH((uint64_t)(int64_t)f2d(a)); pc += 1; break; }
        case VBC_OP_FEQ: { uint64_t a, b; POP2(a, b); PUSH(f2d(a) == f2d(b)); pc += 1; break; }

        case VBC_OP_JMP: {
            int32_t o;
            size_t op = pc + 1;
            if (rd_s32(code, code_len, &op, &o)) VM_FAIL("truncated JMP");
            int64_t t = (int64_t)pc + 4 + o;
            if (t < 0 || t >= (int64_t)code_len) VM_FAIL("JMP target out of bounds");
            pc = (uint32_t)t;
            break;
        }
        case VBC_OP_JZ: {
            int32_t o;
            size_t op = pc + 1;
            if (rd_s32(code, code_len, &op, &o)) VM_FAIL("truncated JZ");
            uint64_t cond; POP1(cond);
            if (cond == 0) {
                int64_t t = (int64_t)pc + 4 + o;
                if (t < 0 || t >= (int64_t)code_len) VM_FAIL("JZ target out of bounds");
                pc = (uint32_t)t;
            } else {
                pc += 5;
            }
            break;
        }
        case VBC_OP_JNZ: {
            int32_t o;
            size_t op = pc + 1;
            if (rd_s32(code, code_len, &op, &o)) VM_FAIL("truncated JNZ");
            uint64_t cond; POP1(cond);
            if (cond != 0) {
                int64_t t = (int64_t)pc + 4 + o;
                if (t < 0 || t >= (int64_t)code_len) VM_FAIL("JNZ target out of bounds");
                pc = (uint32_t)t;
            } else {
                pc += 5;
            }
            break;
        }

        case VBC_OP_CALL: {
            uint32_t idx;
            size_t op = pc + 1;
            if (rd_u32(code, code_len, &op, &idx)) VM_FAIL("truncated CALL");
            if (idx >= vm->n_funcs) VM_FAIL("call to unknown function %u", idx);
            const VatrBcFunc *f = &vm->funcs[idx];
            if (sp < f->n_params) VM_FAIL("call %u: stack underflow", idx);
            uint32_t base = (uint32_t)(sp - f->n_params);
            if ((uint64_t)base + f->n_locals > VM_STACK_CAP)
                VM_FAIL("call %u: stack overflow", idx);
            if (fc + 1 > VM_DEPTH_CAP) VM_FAIL("call depth exceeded (%u)", fc);
            for (uint32_t i = f->n_params; i < f->n_locals; i++)
                stack[base + i] = 0;
            sp = base + f->n_locals;
            frames[fc].base = base;
            frames[fc].func = idx;
            frames[fc].ret_pc = pc + 5;
            fc++;
            pc = f->code_offset;
            break;
        }

        case VBC_OP_CALL_INDIRECT: {
            /* A fn value (function-table index) is on the stack top, above the
             * already-pushed arguments. Pop it, then frame it exactly like CALL;
             * ret_pc is pc+1 because this opcode has no operand. */
            uint64_t fidx; POP1(fidx);
            uint32_t idx = (uint32_t)fidx;
            if (idx >= vm->n_funcs) VM_FAIL("indirect call to unknown function %u", idx);
            const VatrBcFunc *f = &vm->funcs[idx];
            if (sp < f->n_params) VM_FAIL("indirect call %u: stack underflow", idx);
            uint32_t base = (uint32_t)(sp - f->n_params);
            if ((uint64_t)base + f->n_locals > VM_STACK_CAP)
                VM_FAIL("indirect call %u: stack overflow", idx);
            if (fc + 1 > VM_DEPTH_CAP) VM_FAIL("call depth exceeded (%u)", fc);
            for (uint32_t i = f->n_params; i < f->n_locals; i++)
                stack[base + i] = 0;
            sp = base + f->n_locals;
            frames[fc].base = base;
            frames[fc].func = idx;
            frames[fc].ret_pc = pc + 1;
            fc++;
            pc = f->code_offset;
            break;
        }

        case VBC_OP_RET: {
            uint64_t v; POP1(v);
            if (fc == 1) { if (ret) *ret = (int64_t)v; goto halt; }
            fc--;
            uint32_t base = frames[fc].base;
            uint32_t rpc = frames[fc].ret_pc;
            sp = base;
            PUSH(v);
            pc = rpc;
            break;
        }
        case VBC_OP_RETV: {
            if (fc == 1) { if (ret) *ret = 0; goto halt; }
            fc--;
            uint32_t base = frames[fc].base;
            uint32_t rpc = frames[fc].ret_pc;
            sp = base;
            pc = rpc;
            break;
        }

        case VBC_OP_ADDR: {
            uint16_t slot;
            size_t o = pc + 1;
            if (rd_u16(code, code_len, &o, &slot)) VM_FAIL("truncated ADDR");
            uint32_t base = frames[fc - 1].base;
            uint32_t n_loc = vm->funcs[frames[fc - 1].func].n_locals;
            if ((uint32_t)slot >= n_loc) VM_FAIL("local slot %u out of range", slot);
            PUSH((uint64_t)(uintptr_t)&stack[base + slot]);
            pc += 3;
            break;
        }
        case VBC_OP_DEREF: {
            uint8_t sz;
            size_t o = pc + 1;
            if (rd_u8(code, code_len, &o, &sz)) VM_FAIL("truncated DEREF");
            uint64_t p; POP1(p);
            if (sz != 1 && sz != 2 && sz != 4 && sz != 8)
                VM_FAIL("invalid dereference size %u", sz);
            if (!reg_contains(&ctx, (uintptr_t)p, sz))
                VM_FAIL("pointer dereference out of bounds (0x%llX, size %u)",
                        (unsigned long long)p, (unsigned)sz);
            uint64_t v = 0;
            memcpy(&v, (void *)(uintptr_t)p, sz);
            PUSH(v);
            pc += 2;
            break;
        }
        case VBC_OP_STOREF: {
            uint8_t sz;
            size_t o = pc + 1;
            if (rd_u8(code, code_len, &o, &sz)) VM_FAIL("truncated STOREF");
            uint64_t v, p; POP2(p, v); /* value on top, pointer below */
            if (sz != 1 && sz != 2 && sz != 4 && sz != 8)
                VM_FAIL("invalid store size %u", sz);
            if (!reg_contains(&ctx, (uintptr_t)p, sz))
                VM_FAIL("pointer store out of bounds (0x%llX, size %u)",
                        (unsigned long long)p, (unsigned)sz);
            memcpy((void *)(uintptr_t)p, &v, sz);
            PUSH(v); /* the assignment expression yields the stored value */
            pc += 2;
            break;
        }
        case VBC_OP_BOUNDS_CHECK: {
            /* Fixed-size local array index guard: pop idx, read the array's
             * compile-time size from the instruction stream, trap if idx is
             * out of [0, size), else push idx back for the stride/ADD that
             * follows. Gives precise diagnostics instead of a silent OOB. */
            uint32_t bsize;
            size_t o = pc + 1;
            if (rd_u32(code, code_len, &o, &bsize)) VM_FAIL("truncated BOUNDS_CHECK");
            uint64_t bidx; POP1(bidx);
            if ((int64_t)bidx < 0 || (uint64_t)bidx >= (uint64_t)bsize) {
                VM_FAIL("array index out of bounds (idx=%lld, size=%u)",
                        (long long)(int64_t)bidx, (unsigned)bsize);
            }
            PUSH(bidx);
            pc += 5; /* opcode (1) + u32 size (4) */
            break;
        }
        case VBC_OP_CALL_NATIVE: {
            uint8_t nid0, nid1, nargs, rt;
            size_t o = pc + 1;
            if (rd_u8(code, code_len, &o, &nid0)) VM_FAIL("truncated CALL_NATIVE");
            if (rd_u8(code, code_len, &o, &nid1)) VM_FAIL("truncated CALL_NATIVE");
            if (rd_u8(code, code_len, &o, &nargs)) VM_FAIL("truncated CALL_NATIVE");
            if (rd_u8(code, code_len, &o, &rt)) VM_FAIL("truncated CALL_NATIVE");
            uint16_t nid = (uint16_t)(nid0 | (nid1 << 8));
            if (nid >= VATR_NATIVE_COUNT) VM_FAIL("unknown native id %u", nid);
            if ((size_t)nargs > sp) VM_FAIL("native call: stack underflow");
            uint64_t args[16];
            if (nargs > 16) VM_FAIL("native call: too many args");
            for (uint8_t i = 0; i < nargs; i++) args[nargs - 1 - i] = stack[--sp];
            uint64_t res = kNatives[nid](&ctx, args, nargs);
            if (ctx.failed) {
                free(stack);
                free(ctx.regs);
                return 1;
            }
            if (rt != VBC_T_VOID) PUSH(res);
            pc += 5;
            break;
        }

        case VBC_OP_NEW_ENUM: {
            uint16_t tag; uint8_t uoff, total, n;
            size_t o = pc + 1;
            if (rd_u8(code, code_len, &o, &((uint8_t *)&tag)[0])) VM_FAIL("truncated NEW_ENUM");
            if (rd_u8(code, code_len, &o, &((uint8_t *)&tag)[1])) VM_FAIL("truncated NEW_ENUM");
            if (rd_u8(code, code_len, &o, &uoff)) VM_FAIL("truncated NEW_ENUM");
            if (rd_u8(code, code_len, &o, &total)) VM_FAIL("truncated NEW_ENUM");
            if (rd_u8(code, code_len, &o, &n)) VM_FAIL("truncated NEW_ENUM");
            if (n > 16) VM_FAIL("enum ctor: too many payloads");
            if ((size_t)n > sp) VM_FAIL("enum ctor: stack underflow");
            uint8_t poff[16], psz[16];
            for (uint8_t i = 0; i < n; i++) {
                if (rd_u8(code, code_len, &o, &poff[i])) VM_FAIL("truncated NEW_ENUM");
                if (rd_u8(code, code_len, &o, &psz[i])) VM_FAIL("truncated NEW_ENUM");
            }
            uint64_t payloads[16];
            for (uint8_t i = 0; i < n; i++) payloads[n - 1 - i] = stack[--sp];
            if (total < 4) VM_FAIL("enum ctor: size too small for 4-byte tag");
            uint8_t *p = (uint8_t *)malloc(total);
            if (!p) VM_FAIL("enum ctor: malloc failed");
            uint32_t t = (uint32_t)tag;
            memcpy(p, &t, 4);
            for (uint8_t i = 0; i < n; i++) {
                uint8_t sz = psz[i];
                if (sz != 1 && sz != 2 && sz != 4 && sz != 8) {
                    free(p); VM_FAIL("enum ctor: invalid payload size %u", (unsigned)sz);
                }
                if ((size_t)uoff + poff[i] + sz > total) {
                    free(p); VM_FAIL("enum ctor: payload out of bounds");
                }
                memcpy(p + uoff + poff[i], &payloads[i], sz);
            }
            reg_add(&ctx, (uintptr_t)p, total, 1);
            PUSH((uint64_t)(uintptr_t)p);
            pc += 6 + 2 * n;
            break;
        }
        case VBC_OP_GET_TAG: {
            uint64_t p; POP1(p);
            if (!reg_contains(&ctx, (uintptr_t)p, 4))
                VM_FAIL("enum tag read out of bounds (0x%llX)",
                        (unsigned long long)p);
            uint32_t t; memcpy(&t, (void *)(uintptr_t)p, 4);
            PUSH((uint64_t)t);
            pc += 1;
            break;
        }
        case VBC_OP_GET_PAYLOAD: {
            uint8_t field, byteoff, sz;
            size_t o = pc + 1;
            if (rd_u8(code, code_len, &o, &field)) VM_FAIL("truncated GET_PAYLOAD");
            if (rd_u8(code, code_len, &o, &byteoff)) VM_FAIL("truncated GET_PAYLOAD");
            if (rd_u8(code, code_len, &o, &sz)) VM_FAIL("truncated GET_PAYLOAD");
            (void)field;
            uint64_t p; POP1(p);
            if (sz != 1 && sz != 2 && sz != 4 && sz != 8)
                VM_FAIL("invalid payload size %u", (unsigned)sz);
            if (!reg_contains(&ctx, (uintptr_t)p, (size_t)byteoff + sz))
                VM_FAIL("enum payload out of bounds (0x%llX, off %u, size %u)",
                        (unsigned long long)p, (unsigned)byteoff, (unsigned)sz);
            uint64_t v = 0;
            memcpy(&v, (uint8_t *)(uintptr_t)p + byteoff, sz);
            PUSH(v);
            pc += 4;
            break;
        }

        default:
            VM_FAIL("illegal opcode 0x%02X at 0x%X", op, (unsigned)pc);
        }
    }

halt:
    free(stack);
    free(ctx.regs);
    return 0;
#undef VM_FAIL
#undef PUSH
#undef POP
#undef PC_IN_BOUNDS
}

/* ------------------------------------------------------------------ */
/* Driver                                                              */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv) {
    const char *path = NULL;
    int trace = 0;
    int path_i = -1;
    for (int i = 1; i < argc; i++) {
        if (path_i >= 0) break;   /* once the module path is found, the rest are program args */
        if (strcmp(argv[i], "--trace") == 0 || strcmp(argv[i], "-t") == 0) {
            trace = 1;
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "vatrvm: unknown option '%s'\n", argv[i]);
            return 3;
        } else {
            path = argv[i];
            path_i = i;
        }
    }
    if (!path) {
        fprintf(stderr, "usage: vatrvm [--trace|-t] module.vatbc [program args...]\n");
        return 3;
    }

    VatrVm vm;
    VatrError err;
    if (vatr_vm_load(path, &vm, &err)) {
        fprintf(stderr, "error: %s\n", err.message);
        return 3;
    }

    /* Batch 96: the program's argv = { module path, args after it }, matching
     * how a native binary sees argv[0]=prog, argv[1..]=extras. */
    int pargc = 1 + (argc - path_i - 1);
    char **pargv = (char **)malloc(sizeof(char *) * ((size_t)pargc + 1));
    if (!pargv) { vatr_vm_free(&vm); return 3; }
    pargv[0] = argv[path_i];
    for (int k = 1; k < pargc; k++) pargv[k] = argv[path_i + k];
    pargv[pargc] = NULL;

    int64_t ret = 0;
    if (vatr_vm_run(&vm, trace, pargc, pargv, &ret, &err)) {
        fprintf(stderr, "error: %s\n", err.message);
        free(pargv);
        vatr_vm_free(&vm);
        return 2;
    }
    free(pargv);
    vatr_vm_free(&vm);
    return (int)(ret & 0xFF);
}
