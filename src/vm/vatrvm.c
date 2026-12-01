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

static int vm_rt_err(VatrError *err, uint64_t *stack, const char *fmt, ...) {
    char msg[256];
    va_list va;
    va_start(va, fmt);
    vsnprintf(msg, sizeof(msg), fmt, va);
    va_end(va);
    free(stack);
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
    case VBC_OP_RET: return "RET";
    case VBC_OP_RETV: return "RETV";
    default: return "?";
    }
}

static double f2d(uint64_t b) { double d; memcpy(&d, &b, 8); return d; }
static uint64_t d2f(double d) { uint64_t b; memcpy(&b, &d, 8); return b; }

int vatr_vm_run(const VatrVm *vm, int trace, int64_t *ret, VatrError *err) {
    uint64_t *stack = (uint64_t *)malloc(VM_STACK_CAP * sizeof(uint64_t));
    if (!stack) return load_err(err, "VM: out of memory");
    size_t sp = 0;
    VmFrame frames[VM_DEPTH_CAP];
    uint32_t fc = 0;

    const VatrBcFunc *entryf = &vm->funcs[vm->entry];
    for (uint32_t i = 0; i < entryf->n_locals; i++) stack[sp++] = 0;
    frames[fc].base = 0;
    frames[fc].func = vm->entry;
    frames[fc].ret_pc = 0;
    fc = 1;

    uint32_t pc = entryf->code_offset;
    const uint8_t *code = vm->code;
    const uint32_t code_len = vm->code_len;

    /* helper macro: report a runtime error and unwind (never returns) */
#define VM_FAIL(...) return vm_rt_err(err, stack, __VA_ARGS__)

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
            uint8_t slot;
            size_t o = pc + 1;
            if (rd_u8(code, code_len, &o, &slot)) VM_FAIL("truncated LOAD");
            uint32_t base = frames[fc - 1].base;
            uint32_t n_loc = vm->funcs[frames[fc - 1].func].n_locals;
            if ((uint32_t)slot >= n_loc) VM_FAIL("local slot %u out of range", slot);
            PUSH(stack[base + slot]);
            pc += 2;
            break;
        }
        case VBC_OP_STORE: {
            uint8_t slot;
            size_t o = pc + 1;
            if (rd_u8(code, code_len, &o, &slot)) VM_FAIL("truncated STORE");
            uint32_t base = frames[fc - 1].base;
            uint32_t n_loc = vm->funcs[frames[fc - 1].func].n_locals;
            if ((uint32_t)slot >= n_loc) VM_FAIL("local slot %u out of range", slot);
            uint64_t v; POP1(v);
            stack[base + slot] = v;
            pc += 2;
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

        default:
            VM_FAIL("illegal opcode 0x%02X at 0x%X", op, (unsigned)pc);
        }
    }

halt:
    free(stack);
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
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--trace") == 0 || strcmp(argv[i], "-t") == 0) {
            trace = 1;
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "vatrvm: unknown option '%s'\n", argv[i]);
            return 3;
        } else {
            path = argv[i];
        }
    }
    if (!path) {
        fprintf(stderr, "usage: vatrvm [--trace|-t] module.vatbc\n");
        return 3;
    }

    VatrVm vm;
    VatrError err;
    if (vatr_vm_load(path, &vm, &err)) {
        fprintf(stderr, "error: %s\n", err.message);
        return 3;
    }

    int64_t ret = 0;
    if (vatr_vm_run(&vm, trace, &ret, &err)) {
        fprintf(stderr, "error: %s\n", err.message);
        vatr_vm_free(&vm);
        return 2;
    }
    vatr_vm_free(&vm);
    return (int)(ret & 0xFF);
}
