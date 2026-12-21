#ifndef VATR_BC_H
#define VATR_BC_H

#include "vatr_arena.h"
#include "vatr_error.h"
#include "vatr_hir.h"

#include <stddef.h>
#include <stdint.h>

/*
 * Vatric Bytecode (VBC) -- stack-based intermediate representation for the
 * second backend (task 7). The compiler lowers a type-checked program to VBC
 * when invoked with `--backend=vm`, and the standalone vatrvm interpreter
 * executes the resulting .vatbc module.
 *
 * The VM is a 64-bit stack machine: every value stack slot and local variable
 * is one 64-bit word. Types are static (known from the bytecode, not tagged at
 * runtime). Narrower integers are normalised to 64-bit (i8..i64 -> I64 with
 * sign extension, u8..u64 -> U64 with zero extension), so the VBC only knows
 * I64 / U64 / F64 / STR.
 *
 * Instruction encoding: a 1-byte opcode followed by a fixed-width operand
 * (little-endian) whose width is determined by the opcode (u8 / u32 / u64 /
 * f64 / i64 / s32). No variable-length encoding; decoding is O(1).
 *
 * Scope (VM backend): numeric literals, string literals, let/var/const,
 * if/else, while, for, function calls (including recursion), integer and
 * float arithmetic/comparison. Unsupported constructs -- pointers, structs,
 * arrays, parallel_for/spawn/sync, GPU kernels -- produce a
 * "VM backend not supported yet" error at compile time.
 */

/* --- type tags (VBC) ------------------------------------------------- */
typedef enum {
    VBC_T_VOID = 0,
    VBC_T_I64 = 1,
    VBC_T_U64 = 2,
    VBC_T_F64 = 3,
    VBC_T_STR = 4,
} VbcType;

/* --- opcodes --------------------------------------------------------- */
typedef enum {
    VBC_OP_HALT = 0x00,      /* -            program end                     */
    VBC_OP_NOP = 0x01,       /* -            no-op                           */
    VBC_OP_PUSH_I64 = 0x02,  /* i64          -> v                            */
    VBC_OP_PUSH_U64 = 0x03,  /* u64          -> v                            */
    VBC_OP_PUSH_F64 = 0x04,  /* f64          -> v                            */
    VBC_OP_PUSH_STR = 0x05,  /* u32 const_idx -> ptr                         */
    VBC_OP_LOAD = 0x06,      /* u16 slot     -> locals[slot]                 */
    VBC_OP_STORE = 0x07,     /* u16 slot     v ->                            */
    VBC_OP_DUP = 0x08,       /* -            a -> a,a                        */
    VBC_OP_POP = 0x09,       /* -            a ->                            */
    VBC_OP_ADD = 0x0A,       /* -            a,b -> a+b                      */
    VBC_OP_SUB = 0x0B,       /* -            a,b -> a-b                      */
    VBC_OP_MUL = 0x0C,       /* -            a,b -> a*b                      */
    VBC_OP_IDIV = 0x0D,      /* -            a,b -> a/b   signed             */
    VBC_OP_UDIV = 0x0E,      /* -            a,b -> a/b   unsigned           */
    VBC_OP_IMOD = 0x0F,      /* -            a,b -> a%b   signed             */
    VBC_OP_UMOD = 0x10,      /* -            a,b -> a%b   unsigned           */
    VBC_OP_EQ = 0x11,        /* -            a,b -> (a==b)                   */
    VBC_OP_NE = 0x12,        /* -            a,b -> (a!=b)                   */
    VBC_OP_ILT = 0x13,       /* -            a,b -> (a<b)   signed           */
    VBC_OP_ILE = 0x14,       /* -            a,b -> (a<=b) signed            */
    VBC_OP_IGT = 0x15,       /* -            a,b -> (a>b)   signed           */
    VBC_OP_IGE = 0x16,       /* -            a,b -> (a>=b) signed            */
    VBC_OP_ULT = 0x17,       /* -            a,b -> (a<b)   unsigned         */
    VBC_OP_ULE = 0x18,       /* -            a,b -> (a<=b) unsigned          */
    VBC_OP_UGT = 0x19,       /* -            a,b -> (a>b)   unsigned         */
    VBC_OP_UGE = 0x1A,       /* -            a,b -> (a>=b) unsigned          */
    VBC_OP_FADD = 0x1B,      /* -            a,b -> a+b   f64                */
    VBC_OP_FSUB = 0x1C,      /* -            a,b -> a-b   f64                */
    VBC_OP_FMUL = 0x1D,      /* -            a,b -> a*b   f64                */
    VBC_OP_FDIV = 0x1E,      /* -            a,b -> a/b   f64                */
    VBC_OP_FLT = 0x1F,       /* -            a,b -> (a<b) f64                */
    VBC_OP_FLE = 0x20,       /* -            a,b -> (a<=b) f64               */
    VBC_OP_FGT = 0x21,       /* -            a,b -> (a>b) f64                */
    VBC_OP_FGE = 0x22,       /* -            a,b -> (a>=b) f64               */
    VBC_OP_JMP = 0x23,       /* s32 off      -        pc += off              */
    VBC_OP_JZ = 0x24,        /* s32 off      cond ->  if 0, pc += off        */
    VBC_OP_JNZ = 0x25,       /* s32 off      cond ->  if !=0, pc += off      */
    VBC_OP_CALL = 0x26,      /* u32 func_idx args -> ret                    */
    VBC_OP_RET = 0x27,       /* -            ret -> (caller)                 */
    VBC_OP_RETV = 0x28,      /* -            -        return void            */
    VBC_OP_ADDR = 0x29,      /* u16 slot     -        -> &locals[slot]       */
    VBC_OP_DEREF = 0x2A,     /* u8 size      ptr      -> value               */
    VBC_OP_STOREF = 0x2B,    /* u8 size      ptr,val  -> (store)             */
    VBC_OP_CALL_NATIVE = 0x2C, /* u16 id u8 nargs u8 rettype args -> ret     */
    VBC_OP_NEW_ENUM = 0x2D,  /* tag u16, unoff u8, total u8, n u8,
                                n * (off u8, sz u8)  payloads -> ptr         */
    VBC_OP_GET_TAG = 0x2E,   /* -            ptr      -> tag(i64)             */
    VBC_OP_GET_PAYLOAD = 0x2F, /* field u8, byteoff u8, sz u8  ptr -> value   */
    VBC_OP_SHL = 0x30,       /* -            a,b      -> a << (b & 63)        */
    VBC_OP_SHR = 0x31,       /* -            a,b      -> a >> (b & 63) arith  */
    VBC_OP_USHR = 0x3D,      /* -            a,b      -> a >> (b & 63) logical */
    VBC_OP_BITAND = 0x32,    /* -            a,b      -> a & b                */
    VBC_OP_IXOR = 0x36,      /* -            a,b      -> a ^ b                */
    VBC_OP_IOR = 0x37,       /* -            a,b      -> a | b                */
    VBC_OP_GLOAD = 0x38,     /* u8 idx                -> globals[idx]         */
    VBC_OP_GSTORE = 0x39,    /* u8 idx       val      -> globals[idx]         */
    VBC_OP_I2F = 0x3A,       /* -            a(i64)   -> (double)a            */
    VBC_OP_F2I = 0x3B,       /* -            a(f64)   -> (int64_t)a truncate  */
    VBC_OP_FEQ = 0x3C,       /* -            a,b      -> (a==b) f64           */
    VBC_OP_NEG = 0x33,       /* -            a        -> -a                   */
    VBC_OP_BITNOT = 0x34,    /* -            a        -> ~a                   */
    VBC_OP_LOGNOT = 0x35,    /* -            a        -> (a==0 ? 1 : 0)       */
    VBC_OP_BOUNDS_CHECK = 0x40, /* u32 size    idx      -> idx (trap if idx<0
                                              || idx>=size). VM-only safety
                                              net for fixed-size local arrays;
                                              emitted by the Vatric codegen,
                                              never by the C emitter. */
    VBC_OP_CALL_INDIRECT = 0x41, /* -          args,func_idx -> ret. Pops a
                                              function-table index (a fn value)
                                              off the stack top and calls it,
                                              like CALL but the index is dynamic. */
} VbcOp;

/* Registered C natives exposed to Vatric FFI. The VM only supports these
 * builtin C functions (see README "FFI 与内存管理"); ids are shared between
 * the bytecode emitter and the interpreter. */
typedef enum {
    VATR_NATIVE_PRINT = 0, /* __vatr_print(byte*) -> i32   */
    VATR_NATIVE_PUTS,      /* puts(byte*)        -> i32   */
    VATR_NATIVE_MALLOC,    /* malloc(u64)        -> void* */
    VATR_NATIVE_FREE,      /* free(void*)        -> void  */
} VatrNative;

/* Map an extern function name to a registered native id, or -1 if unsupported. */
int vatr_native_lookup(const char *name, size_t len);

/* --- in-memory module ------------------------------------------------ */
typedef struct {
    uint8_t tag;      /* VbcType */
    uint64_t bits;    /* payload (for STR: offset into the string blob) */
} VatrBcConst;

typedef struct {
    uint32_t code_offset;  /* offset of this function's code in the code blob */
    uint8_t n_params;
    uint8_t ret_type;      /* VbcType, VBC_T_VOID if void */
    uint16_t n_locals;     /* total local slots (params + extra locals) */
    uint8_t *param_types;  /* n_params entries of VbcType */
    uint32_t code_len;
} VatrBcFunc;

typedef struct VatrBcModule {
    VatrArena *arena;
    VatrBcConst *consts;   size_t n_consts, cap_consts;
    uint8_t *str_blob;     size_t str_len, cap_str;
    VatrBcFunc *funcs;     size_t n_funcs, cap_funcs;
    uint8_t *code;         size_t code_len, cap_code;
    uint32_t entry;        /* index of `main` (function 0) */
} VatrBcModule;

/* Module magic "VBC\x01" + version 2. Version 2 widened the LOAD/STORE/ADDR
 * slot operand from u8 to u16 (so a function may address >255 local slots, e.g.
 * a [i64;256] local array followed by more locals). Version-1 .vatbc files are
 * rejected by the VM and must be recompiled. */
#define VATR_BC_MAGIC0 'V'
#define VATR_BC_MAGIC1 'B'
#define VATR_BC_MAGIC2 'C'
#define VATR_BC_MAGIC3 0x01
#define VATR_BC_VERSION 2

/*
 * Compile a type-checked program to an in-memory VBC module.
 * Returns NULL on failure (fills err). The module is arena-backed.
 */
VatrBcModule *vatr_bc_compile(const VatrHir *hir, VatrArena *arena,
                              VatrError *err);

/* Serialize a module to a .vatbc file. Returns 0 on success. */
int vatr_bc_write(const VatrBcModule *m, const char *path, VatrError *err);

/* Free a module produced by vatr_bc_compile (arena-owned; mostly a no-op). */
void vatr_bc_free(VatrBcModule *m);

#endif /* VATR_BC_H */
