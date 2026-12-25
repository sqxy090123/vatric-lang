#include "vatr_codegen.h"

#include "vatr_ast.h"
#include "vatr_token.h"

#include <llvm-c/Analysis.h>
#include <llvm-c/Core.h>
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Batch 131: LLVM 21 compatibility. Opaque pointers are mandatory from LLVM 17
 * on; the typed-pointer/array C APIs are deprecated there. LLVMPointerTypeInContext
 * and LLVMArrayType2 exist from LLVM 17; keep the typed forms for LLVM 14-16 so
 * both branches build. LLVM_VERSION_MAJOR comes from llvm/Config/llvm-config.h. */
#include <llvm/Config/llvm-config.h>
#if LLVM_VERSION_MAJOR >= 17
#define VATR_PTRTYPE(cg, ...) LLVMPointerTypeInContext((cg)->ctx, 0)
#define VATR_ARRTYPE(...)     LLVMArrayType2(__VA_ARGS__)
#else
#define VATR_PTRTYPE(cg, ...) LLVMPointerType(__VA_ARGS__)
#define VATR_ARRTYPE(...)     LLVMArrayType(__VA_ARGS__)
#endif

/* ======================================================================= */
/* Codegen state                                                           */
/* ======================================================================= */

typedef struct StructEntry {
    const VatrStructDef *def;
    LLVMTypeRef llvm;
    size_t *field_elem; /* LLVM body element index per real field */
    int building;       /* 1 while build_struct_body is in progress */
} StructEntry;

/* A lowered enum: a packed LLVM struct `{ i32 tag, ...pad..., [union x i8] }`. */
typedef struct EnumEntry {
    const VatrEnumDef *def;
    LLVMTypeRef llvm;
    int union_elem; /* LLVM body element index of the union byte array, -1 if none */
} EnumEntry;

typedef struct Bind {
    VatrToken name;
    LLVMValueRef alloca; /* stack slot for the variable */
    /* When set (captured worker variables in parallel_for), `alloca` holds a
     * *pointer* to the real slot instead of the slot itself: reads deref the
     * pointer then load; writes deref then store. This lets a worker thread
     * see and mutate a variable owned by the parent frame. */
    int indirect;
} Bind;

typedef struct Scope {
    struct Scope *parent;
    Bind *b;
    size_t n, cap;
} Scope;

typedef struct CG {
    LLVMContextRef ctx;
    LLVMModuleRef mod;
    LLVMBuilderRef b;
    const VatrHir *hir;
    VatrArena *scratch; /* for temporary string formatting / entries */

    StructEntry *structs;
    size_t struct_n, struct_cap;

    EnumEntry *enums;
    size_t enum_n, enum_cap;

    const VatrType *cur_ret; /* return type of the function being built */
    LLVMValueRef cur_fn;     /* function currently being built */

    /* break/continue targets for the innermost enclosing loop. break jumps to
     * the loop's merge block; continue jumps to the condition (while) or step
     * (for) block. A fixed-size stack handles nested loops. */
    LLVMBasicBlockRef loop_break[64];
    LLVMBasicBlockRef loop_cont[64];
    int loop_depth;

    int spawn_seq; /* unique-id counter for spawn wrappers */
    int pf_seq;    /* unique-id counter for parallel_for workers */

    VatrError err;
    int failed;
} CG;

/* ======================================================================= */
/* Small helpers                                                           */
/* ======================================================================= */

static int name_eq(const VatrToken *a, const VatrToken *b) {
    return a->length == b->length && memcmp(a->start, b->start, a->length) == 0;
}

/* NUL-terminated copy of a token span (LLVM wants C strings, not spans). */
static const char *tok_cstr(CG *cg, const VatrToken *t) {
    return vatr_arena_strndup(cg->scratch, t->start, t->length);
}

static void cg_error(CG *cg, const VatrNode *node, const char *fmt, ...) {
    if (cg->failed) return;
    cg->failed = 1;
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    vatr_error_set(&cg->err, VATR_ERR_CODEGEN,
                   node ? node->line : 0, node ? node->col : 0, "%s", msg);
}

static int is_signed_type(VatrTypeKind k) {
    return k == VATR_TYPE_I8 || k == VATR_TYPE_I16 || k == VATR_TYPE_I32 ||
           k == VATR_TYPE_I64 || k == VATR_TYPE_ISIZE;
}

static int is_float_type(VatrTypeKind k) {
    return k == VATR_TYPE_F32 || k == VATR_TYPE_F64;
}

static int is_int_type(VatrTypeKind k) {
    return k == VATR_TYPE_I8 || k == VATR_TYPE_I16 || k == VATR_TYPE_I32 ||
           k == VATR_TYPE_I64 || k == VATR_TYPE_U8 || k == VATR_TYPE_U16 ||
           k == VATR_TYPE_U32 || k == VATR_TYPE_U64 || k == VATR_TYPE_ISIZE ||
           k == VATR_TYPE_USIZE;
}

/* ======================================================================= */
/* Scope management                                                        */
/* ======================================================================= */

static Bind *scope_find(CG *cg, Scope *scope, const VatrToken *name) {
    (void)cg;
    for (Scope *s = scope; s; s = s->parent) {
        for (size_t i = s->n; i > 0; i--) {
            if (name_eq(&s->b[i - 1].name, name)) return &s->b[i - 1];
        }
    }
    return NULL;
}

static void scope_declare(CG *cg, Scope *scope, const VatrToken *name,
                          LLVMValueRef alloca) {
    if (scope->n == scope->cap) {
        size_t nc = scope->cap ? scope->cap * 2 : 8;
        Bind *nb = (Bind *)vatr_arena_calloc(cg->scratch, nc, sizeof(Bind));
        if (scope->n) memcpy(nb, scope->b, scope->n * sizeof(Bind));
        scope->b = nb;
        scope->cap = nc;
    }
    Bind *bi = &scope->b[scope->n++];
    bi->name = *name;
    bi->alloca = alloca;
}

/* Same as scope_declare but marks the binding as an indirect (captured)
 * slot, where `alloca` holds a pointer to the real slot. */
static void scope_declare_indirect(CG *cg, Scope *scope, const VatrToken *name,
                                   LLVMValueRef alloca) {
    scope_declare(cg, scope, name, alloca);
    scope->b[scope->n - 1].indirect = 1;
}

/* ======================================================================= */
/* LLVM type lowering                                                      */
/* ======================================================================= */

static LLVMTypeRef type_of(CG *cg, const VatrType *t);

static StructEntry *get_struct_entry(CG *cg, const VatrStructDef *def) {
    for (size_t i = 0; i < cg->struct_n; i++) {
        if (cg->structs[i].def == def) return &cg->structs[i];
    }
    if (cg->struct_n == cg->struct_cap) {
        /* Grow by allocating a new block and COPYING the old entries. The
         * scratch arena's calloc does not preserve prior contents across a
         * fresh allocation, so without the copy every previously-registered
         * struct (and its cached LLVM named type) would be forgotten once the
         * table grows past its initial capacity -- producing duplicate
         * LLVMStructCreateNamed types that fail verification. */
        size_t nc = cg->struct_cap ? cg->struct_cap * 2 : 8;
        StructEntry *ns = (StructEntry *)vatr_arena_calloc(cg->scratch, nc,
                                                           sizeof(StructEntry));
        if (cg->struct_n) {
            memcpy(ns, cg->structs, cg->struct_n * sizeof(StructEntry));
        }
        cg->structs = ns;
        cg->struct_cap = nc;
    }
    StructEntry *se = &cg->structs[cg->struct_n++];
    memset(se, 0, sizeof(*se));
    se->def = def;
    se->llvm = LLVMStructCreateNamed(cg->ctx, tok_cstr(cg, &def->name));
    return se;
}

/* Is `se`'s LLVM body currently being built? Guards against infinite
 * recursion for self-referential structs (`struct N { N* next; }`): the
 * recursive pointer field resolves to the opaque named struct, which LLVM
 * accepts as a forward reference inside LLVMStructSetBody. */
static int struct_is_building(CG *cg, StructEntry *se) {
    (void)cg;
    return se->building;
}

static void build_struct_body(CG *cg, StructEntry *se) {
    const VatrStructDef *def = se->def;
    if (se->building) return; /* re-entrant call: body already in progress */
    se->building = 1;
    /* Upper bound on LLVM body elements: at most one gap before each field,
     * one per field, plus a trailing gap. */
    size_t cap = def->field_count * 2 + 2;
    LLVMTypeRef *elems = (LLVMTypeRef *)vatr_arena_calloc(
        cg->scratch, cap ? cap : 1, sizeof(LLVMTypeRef));
    size_t *field_elem = (size_t *)vatr_arena_calloc(
        cg->scratch, def->field_count ? def->field_count : 1, sizeof(size_t));

    LLVMTypeRef i8 = LLVMInt8TypeInContext(cg->ctx);
    size_t cur = 0;
    size_t n = 0;
    for (size_t i = 0; i < def->field_count; i++) {
        const VatrFieldInfo *fi = &def->fields[i];
        if (fi->offset > cur) {
            elems[n++] = VATR_ARRTYPE(i8, fi->offset - cur);
            cur = fi->offset;
        }
        field_elem[i] = n;
        elems[n++] = type_of(cg, fi->type);
        cur += fi->size;
    }
    if (def->size > cur) {
        elems[n++] = VATR_ARRTYPE(i8, def->size - cur);
    }
    LLVMStructSetBody(se->llvm, elems, (unsigned)n, 1 /* packed */);

    se->field_elem = (size_t *)vatr_arena_calloc(
        cg->scratch, def->field_count ? def->field_count : 1, sizeof(size_t));
    memcpy(se->field_elem, field_elem, def->field_count * sizeof(size_t));
    se->building = 0;
}

static EnumEntry *get_enum_entry(CG *cg, const VatrEnumDef *def) {
    for (size_t i = 0; i < cg->enum_n; i++) {
        if (cg->enums[i].def == def) return &cg->enums[i];
    }
    if (cg->enum_n == cg->enum_cap) {
        /* Copy old entries on growth (see get_struct_entry). */
        size_t nc = cg->enum_cap ? cg->enum_cap * 2 : 8;
        EnumEntry *ne = (EnumEntry *)vatr_arena_calloc(cg->scratch, nc,
                                                       sizeof(EnumEntry));
        if (cg->enum_n) {
            memcpy(ne, cg->enums, cg->enum_n * sizeof(EnumEntry));
        }
        cg->enums = ne;
        cg->enum_cap = nc;
    }
    EnumEntry *ee = &cg->enums[cg->enum_n++];
    memset(ee, 0, sizeof(*ee));
    ee->def = def;
    ee->union_elem = -1;
    ee->llvm = LLVMStructCreateNamed(cg->ctx, tok_cstr(cg, &def->name));
    return ee;
}

static void build_enum_body(CG *cg, EnumEntry *ee) {
    const VatrEnumDef *def = ee->def;
    LLVMTypeRef i8 = LLVMInt8TypeInContext(cg->ctx);
    LLVMTypeRef i32 = LLVMInt32TypeInContext(cg->ctx);
    LLVMTypeRef elems[8];
    size_t n = 0;
    size_t cur = 0;
    elems[n++] = i32; /* tag */
    cur = def->tag_size;
    if (def->union_offset > cur) {
        elems[n++] = VATR_ARRTYPE(i8, def->union_offset - cur);
        cur = def->union_offset;
    }
    if (def->union_size > 0) {
        ee->union_elem = (int)n;
        elems[n++] = VATR_ARRTYPE(i8, def->union_size);
        cur = def->union_offset + def->union_size;
    }
    if (def->size > cur) {
        elems[n++] = VATR_ARRTYPE(i8, def->size - cur);
    }
    LLVMStructSetBody(ee->llvm, elems, (unsigned)n, 1 /* packed */);
}

static LLVMTypeRef type_of(CG *cg, const VatrType *t) {
    if (!t) return LLVMInt8TypeInContext(cg->ctx); /* fallback */
    switch (t->kind) {
    case VATR_TYPE_VOID: return LLVMVoidTypeInContext(cg->ctx);
    case VATR_TYPE_BOOL:
    case VATR_TYPE_I8:
    case VATR_TYPE_U8: return LLVMInt8TypeInContext(cg->ctx);
    case VATR_TYPE_I16:
    case VATR_TYPE_U16: return LLVMInt16TypeInContext(cg->ctx);
    case VATR_TYPE_I32:
    case VATR_TYPE_U32: return LLVMInt32TypeInContext(cg->ctx);
    case VATR_TYPE_I64:
    case VATR_TYPE_U64:
    case VATR_TYPE_ISIZE:
    case VATR_TYPE_USIZE: return LLVMInt64TypeInContext(cg->ctx);
    case VATR_TYPE_F32: return LLVMFloatTypeInContext(cg->ctx);
    case VATR_TYPE_F64: return LLVMDoubleTypeInContext(cg->ctx);
    case VATR_TYPE_PTR: return VATR_PTRTYPE(cg, type_of(cg, t->elem), 0);
    case VATR_TYPE_ARRAY:
        return VATR_ARRTYPE(type_of(cg, t->elem), (unsigned)t->array_len);
    case VATR_TYPE_STRUCT: {
        if (!t->struct_def) return LLVMInt8TypeInContext(cg->ctx);
        StructEntry *se = get_struct_entry(cg, t->struct_def);
        /* Self-referential struct: if we're already building this struct's
         * body, return the opaque named type (a valid forward reference) so
         * a pointer field back to this struct doesn't recurse forever. */
        if (!struct_is_building(cg, se)) build_struct_body(cg, se);
        return se->llvm;
    }
    case VATR_TYPE_ENUM: {
        if (!t->enum_def) return LLVMInt8TypeInContext(cg->ctx);
        EnumEntry *ee = get_enum_entry(cg, t->enum_def);
        build_enum_body(cg, ee);
        return ee->llvm;
    }
    default: return LLVMInt8TypeInContext(cg->ctx);
    }
}

/* ======================================================================= */
/* Casting                                                                 */
/* ======================================================================= */

static LLVMValueRef cast_value(CG *cg, LLVMValueRef v, const VatrType *from,
                               const VatrType *to) {
    if (!from || !to) return v;
    if (from->kind == to->kind) {
        /* Pointer-to-pointer with a different pointee (e.g. `void* -> i64*`)
         * still needs a bitcast even though both kinds are PTR. */
        if (from->kind == VATR_TYPE_PTR && from->elem != to->elem) {
            return LLVMBuildBitCast(cg->b, v, type_of(cg, to), "");
        }
        /* Same semantic kind, but the SSA value may have been computed at a
         * wider LLVM integer width -- e.g. a u32 expression `h0 & 0xFF` whose
         * i64 literal widened the AND to i64. Reconcile the actual LLVM width
         * with the declared type's width, otherwise a `return h0 & 0xFF` from a
         * u32 function emits `ret i64` into an i32-returning function and LLVM
         * verify rejects it. */
        if (is_int_type(from->kind)) {
            LLVMTypeRef vt = LLVMTypeOf(v);
            LLVMTypeRef tt = type_of(cg, to);
            if (LLVMGetTypeKind(vt) == LLVMIntegerTypeKind &&
                LLVMGetTypeKind(tt) == LLVMIntegerTypeKind) {
                unsigned vw = LLVMGetIntTypeWidth(vt);
                unsigned tw = LLVMGetIntTypeWidth(tt);
                if (vw > tw) return LLVMBuildTrunc(cg->b, v, tt, "");
                if (vw < tw) {
                    return is_signed_type(from->kind)
                               ? LLVMBuildSExt(cg->b, v, tt, "")
                               : LLVMBuildZExt(cg->b, v, tt, "");
                }
            }
        }
        return v;
    }
    if (from->kind == VATR_TYPE_VOID || to->kind == VATR_TYPE_VOID) return v;
    LLVMTypeRef tt = type_of(cg, to);

    if (is_float_type(from->kind) && is_float_type(to->kind)) {
        if (from->size < to->size) return LLVMBuildFPExt(cg->b, v, tt, "");
        return LLVMBuildFPTrunc(cg->b, v, tt, "");
    }
    if (is_int_type(from->kind) && is_int_type(to->kind)) {
        if (from->size < to->size) {
            return is_signed_type(from->kind) ? LLVMBuildSExt(cg->b, v, tt, "")
                                              : LLVMBuildZExt(cg->b, v, tt, "");
        }
        if (from->size > to->size) return LLVMBuildTrunc(cg->b, v, tt, "");
        return v; /* same width, different signedness: bit pattern identical */
    }
    if (is_int_type(from->kind) && is_float_type(to->kind)) {
        return is_signed_type(from->kind)
                   ? LLVMBuildSIToFP(cg->b, v, tt, "")
                   : LLVMBuildUIToFP(cg->b, v, tt, "");
    }
    if (is_float_type(from->kind) && is_int_type(to->kind)) {
        return is_signed_type(to->kind) ? LLVMBuildFPToSI(cg->b, v, tt, "")
                                        : LLVMBuildFPToUI(cg->b, v, tt, "");
    }
    if (from->kind == VATR_TYPE_PTR && to->kind == VATR_TYPE_PTR) {
        return LLVMBuildBitCast(cg->b, v, tt, "");
    }
    return LLVMBuildBitCast(cg->b, v, tt, "");
}

/* Convert a bool i8 value to an i1 condition. */
static LLVMValueRef as_cond(CG *cg, LLVMValueRef v) {
    LLVMValueRef zero = LLVMConstInt(LLVMInt8TypeInContext(cg->ctx), 0, 0);
    return LLVMBuildICmp(cg->b, LLVMIntNE, v, zero, "cond");
}

/* ======================================================================= */
/* Expression generation                                                   */
/* ======================================================================= */

static LLVMValueRef gen_expr(CG *cg, Scope *scope, const VatrNode *node);
static LLVMValueRef gen_lvalue(CG *cg, Scope *scope, const VatrNode *node);
static void gen_block(CG *cg, Scope *parent, const VatrNode *block);
static int current_block_terminated(CG *cg);

/* Find the variant info (or NULL) of `vn` within `edef`. */
static const VatrEnumVariantInfo *enum_variant_info(CG *cg,
                                                    const VatrEnumDef *edef,
                                                    const VatrToken *vn) {
    (void)cg;
    for (size_t i = 0; i < edef->variant_count; i++) {
        if (name_eq(&edef->variants[i].name, vn)) return &edef->variants[i];
    }
    return NULL;
}

/* Bitcast a pointer to the enum storage `base` to the byte offset `byte_off`
 * and further to a pointer to `ft`. Used to read/write a payload field. */
static LLVMValueRef enum_field_ptr(CG *cg, LLVMValueRef base, size_t byte_off,
                                   const VatrType *ft) {
    LLVMTypeRef i8 = LLVMInt8TypeInContext(cg->ctx);
    LLVMValueRef p0 = LLVMBuildBitCast(cg->b, base, VATR_PTRTYPE(cg, i8, 0), "");
    LLVMValueRef idx = LLVMConstInt(LLVMInt32TypeInContext(cg->ctx),
                                    (uint64_t)byte_off, 0);
    LLVMValueRef pp = LLVMBuildGEP2(cg->b, i8, p0, &idx, 1, "");
    return LLVMBuildBitCast(cg->b, pp,
                            VATR_PTRTYPE(cg, type_of(cg, ft), 0), "");
}

/* Build an enum value `Enum::Variant(a, b, ...)`: a packed struct whose tag is
 * the variant index and whose payload fields are written into the union. */
static LLVMValueRef gen_enum_ctor(CG *cg, Scope *scope, const VatrNode *node) {
    const VatrType *et = (const VatrType *)node->resolved;
    LLVMTypeRef lt = type_of(cg, et);
    const VatrEnumDef *edef = et ? et->enum_def : NULL;
    if (!edef) {
        cg_error(cg, node, "codegen: enum constructor has no enum type");
        return LLVMConstNull(lt);
    }
    const VatrEnumVariantInfo *vi = enum_variant_info(
        cg, edef, &node->u.enum_ctor.variant_name);
    if (!vi) {
        cg_error(cg, node, "codegen: unknown enum variant");
        return LLVMConstNull(lt);
    }
    LLVMValueRef slot = LLVMBuildAlloca(cg->b, lt, "");
    LLVMValueRef tagptr = LLVMBuildStructGEP2(cg->b, lt, slot, 0, "");
    LLVMValueRef tagv = LLVMConstInt(LLVMInt32TypeInContext(cg->ctx),
                                     (uint64_t)(vi - edef->variants), 0);
    LLVMBuildStore(cg->b, tagv, tagptr);

    size_t n = node->u.enum_ctor.args.count;
    for (size_t i = 0; i < n; i++) {
        const VatrNode *a = node->u.enum_ctor.args.items[i];
        LLVMValueRef pv = gen_expr(cg, scope, a);
        pv = cast_value(cg, pv, (const VatrType *)a->resolved, vi->payloads[i]);
        size_t off = edef->union_offset + vi->payload_offsets[i];
        LLVMValueRef pp = enum_field_ptr(cg, slot, off, vi->payloads[i]);
        LLVMBuildStore(cg->b, pv, pp);
    }
    return LLVMBuildLoad2(cg->b, lt, slot, "");
}

/* `match (subj) { Enum::V(a, b) => { ... } _ => { ... } }` lowers to a switch
 * on the tag. Payload bindings are loaded from the subject's union slot. */
static void gen_match(CG *cg, Scope *scope, const VatrNode *node) {
    const VatrType *st = (const VatrType *)node->u.match.subject->resolved;
    if (!st || st->kind != VATR_TYPE_ENUM) return; /* already a type error */
    const VatrEnumDef *edef = st->enum_def;
    LLVMTypeRef lt = type_of(cg, st);
    LLVMTypeRef i32 = LLVMInt32TypeInContext(cg->ctx);

    /* evaluate subject once into a temp slot so payloads can be read from it */
    LLVMValueRef subj = gen_expr(cg, scope, node->u.match.subject);
    LLVMValueRef slot = LLVMBuildAlloca(cg->b, lt, "");
    LLVMBuildStore(cg->b, subj, slot);
    LLVMValueRef tagptr = LLVMBuildStructGEP2(cg->b, lt, slot, 0, "");
    LLVMValueRef tag = LLVMBuildLoad2(cg->b, i32, tagptr, "");

    LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->b));
    size_t n = node->u.match.arms.count;
    LLVMBasicBlockRef *arm_b = (LLVMBasicBlockRef *)vatr_arena_calloc(
        cg->scratch, n ? n : 1, sizeof(LLVMBasicBlockRef));
    for (size_t i = 0; i < n; i++) {
        char nm[32];
        snprintf(nm, sizeof(nm), "match.arm.%zu", i);
        arm_b[i] = LLVMAppendBasicBlockInContext(cg->ctx, fn, nm);
    }
    LLVMBasicBlockRef merge_b =
        LLVMAppendBasicBlockInContext(cg->ctx, fn, "match.end");

    /* determine the default block (wildcard arm) and count switch cases */
    size_t wildcard = (size_t)-1;
    size_t ncases = 0;
    for (size_t i = 0; i < n; i++) {
        if (node->u.match.arms.items[i]->u.match_arm.is_wildcard) wildcard = i;
        else ncases++;
    }
    LLVMBasicBlockRef defb = (wildcard != (size_t)-1) ? arm_b[wildcard]
                                                      : merge_b;
    LLVMValueRef sw = LLVMBuildSwitch(cg->b, tag, defb, (unsigned)ncases);
    for (size_t i = 0; i < n; i++) {
        const VatrNode *arm = node->u.match.arms.items[i];
        if (arm->u.match_arm.is_wildcard) continue;
        const VatrEnumVariantInfo *vi = enum_variant_info(
            cg, edef, &arm->u.match_arm.variant_name);
        if (!vi) continue;
        uint64_t tagv = (uint64_t)(vi - edef->variants);
        LLVMAddCase(sw, LLVMConstInt(i32, tagv, 0), arm_b[i]);
    }

    for (size_t i = 0; i < n; i++) {
        const VatrNode *arm = node->u.match.arms.items[i];
        LLVMPositionBuilderAtEnd(cg->b, arm_b[i]);
        Scope child;
        memset(&child, 0, sizeof(child));
        child.parent = scope;
        if (!arm->u.match_arm.is_wildcard) {
            const VatrEnumVariantInfo *vi = enum_variant_info(
                cg, edef, &arm->u.match_arm.variant_name);
            if (vi) {
                for (size_t j = 0; j < vi->payload_count; j++) {
                    const VatrNode *b = arm->u.match_arm.bindings.items[j];
                    const VatrType *bt = vi->payloads[j];
                    LLVMValueRef pp = enum_field_ptr(
                        cg, slot, edef->union_offset + vi->payload_offsets[j],
                        bt);
                    LLVMValueRef bv = LLVMBuildLoad2(cg->b, type_of(cg, bt), pp,
                                                     "");
                    LLVMValueRef bslot = LLVMBuildAlloca(cg->b, type_of(cg, bt),
                                                         "");
                    LLVMBuildStore(cg->b, bv, bslot);
                    scope_declare(cg, &child, &b->u.ident.name, bslot);
                }
            }
        }
        gen_block(cg, &child, arm->u.match_arm.body);
        if (!current_block_terminated(cg)) LLVMBuildBr(cg->b, merge_b);
    }
    LLVMPositionBuilderAtEnd(cg->b, merge_b);
}

static uint64_t tok_to_u64(const VatrToken *t) {
    const char *s = t->start;
    size_t n = t->length;
    int base = 10;
    size_t i = 0;
    if (n > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        i = 2;
    }
    char buf[64];
    size_t dlen = 0;
    while (i < n && dlen < 63) {
        char c = s[i];
        int ok = (c >= '0' && c <= '9') || (base == 16 &&
                 ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')));
        if (!ok) break;
        buf[dlen++] = c;
        i++;
    }
    buf[dlen] = '\0';
    return (uint64_t)strtoull(buf, NULL, base);
}

static LLVMValueRef gen_int_lit(CG *cg, const VatrNode *node) {
    const VatrType *t = (const VatrType *)node->resolved;
    LLVMTypeRef lt = type_of(cg, t);
    uint64_t v = tok_to_u64(&node->u.int_lit.tok);
    return LLVMConstInt(lt, v, is_signed_type(t->kind) ? 1 : 0);
}

static LLVMValueRef gen_float_lit(CG *cg, const VatrNode *node) {
    const VatrType *t = (const VatrType *)node->resolved;
    const VatrToken *tok = &node->u.float_lit.tok;
    /* strip an f32/f64 suffix for strtod */
    char buf[64];
    size_t n = tok->length;
    if (n > sizeof(buf) - 1) n = sizeof(buf) - 1;   /* leave room for buf[n]='\0' */
    memcpy(buf, tok->start, n);
    if (n >= 3 && (memcmp(buf + n - 3, "f32", 3) == 0 ||
                   memcmp(buf + n - 3, "F32", 3) == 0)) {
        n -= 3;
    }
    buf[n] = '\0';
    double d = strtod(buf, NULL);
    return LLVMConstReal(type_of(cg, t), d);
}

static LLVMValueRef gen_ident(CG *cg, Scope *scope, const VatrNode *node) {
    Bind *b = scope_find(cg, scope, &node->u.ident.name);
    if (!b) {
        cg_error(cg, node, "codegen: undefined identifier");
        return LLVMConstNull(type_of(cg, (const VatrType *)node->resolved));
    }
    LLVMTypeRef ty = type_of(cg, (const VatrType *)node->resolved);
    LLVMValueRef slot = b->alloca;
    if (b->indirect) {
        /* slot holds a pointer to the real slot; deref once for the address */
        slot = LLVMBuildLoad2(cg->b, VATR_PTRTYPE(cg, ty, 0), slot, "");
    }
    return LLVMBuildLoad2(cg->b, ty, slot, "");
}

static LLVMValueRef gen_binary(CG *cg, Scope *scope, const VatrNode *node) {
    const VatrTokenKind op = node->u.binary.op;
    const VatrNode *l = node->u.binary.lhs;
    const VatrNode *r = node->u.binary.rhs;
    const VatrType *rt = (const VatrType *)node->resolved;

    if (op == VATR_TOK_ASSIGN) {
        /* assignable lhs: ident / field / index */
        const VatrType *ltype = (const VatrType *)l->resolved;
        LLVMValueRef rv = gen_expr(cg, scope, r);
        /* assigning the null literal 0 to a pointer: use a real null pointer
         * of the destination type (cast_value can't turn i32 into a pointer). */
        if (ltype->kind == VATR_TYPE_PTR && r->kind == VATR_NODE_INT_LIT &&
            tok_to_u64(&r->u.int_lit.tok) == 0) {
            rv = LLVMConstNull(type_of(cg, ltype));
        } else {
            rv = cast_value(cg, rv, (const VatrType *)r->resolved, ltype);
        }
        LLVMValueRef dst = NULL;
        if (l->kind == VATR_NODE_IDENT) {
            Bind *b = scope_find(cg, scope, &l->u.ident.name);
            if (b) {
                dst = b->alloca;
                if (b->indirect) {
                    /* deref the captured pointer to reach the real slot */
                    dst = LLVMBuildLoad2(cg->b,
                                         VATR_PTRTYPE(cg, type_of(cg, ltype), 0),
                                         dst, "");
                }
            }
        } else if (l->kind == VATR_NODE_FIELD ||
                   l->kind == VATR_NODE_INDEX ||
                   (l->kind == VATR_NODE_UNARY &&
                    l->u.unary.op == VATR_TOK_STAR)) {
            dst = gen_lvalue(cg, scope, l);
        }
        if (!dst) {
            cg_error(cg, node, "codegen: left side of '=' has no address");
            return LLVMConstNull(type_of(cg, rt));
        }
        LLVMBuildStore(cg->b, rv, dst);
        return rv;
    }

    LLVMValueRef lv = gen_expr(cg, scope, l);
    LLVMValueRef rvv = gen_expr(cg, scope, r);
    const VatrType *lt = (const VatrType *)l->resolved;
    const VatrType *rvtype = (const VatrType *)r->resolved;

    /* --relax-types mixed-width operands: the typechecker keeps each operand's
     * declared (narrow) type but takes the operation's result from the wider
     * type. Widen the narrower value here so both sides of the LLVM add/cmp
     * share a type; only widening (never narrowing) is applied. */
    if (lt && rvtype && lt->kind != rvtype->kind &&
        ((is_int_type(lt->kind) && is_int_type(rvtype->kind)) ||
         (is_float_type(lt->kind) && is_float_type(rvtype->kind)))) {
        const VatrType *wider = lt->size >= rvtype->size ? lt : rvtype;
        if (lt->size < rvtype->size) lv = cast_value(cg, lv, lt, wider);
        else if (rvtype->size < lt->size) rvv = cast_value(cg, rvv, rvtype, wider);
    }
    (void)lt;
    (void)rvtype;

    /* comparison -> bool */
    switch (op) {
    case VATR_TOK_EQEQ:
    case VATR_TOK_NEQ:
    case VATR_TOK_LT:
    case VATR_TOK_LE:
    case VATR_TOK_GT:
    case VATR_TOK_GE: {
        LLVMIntPredicate ip = LLVMIntEQ;
        LLVMRealPredicate fp = LLVMRealOEQ;
        int is_float = is_float_type(rt->kind) ? 0 : 0;
        if (is_float_type(((const VatrType *)l->resolved)->kind)) is_float = 1;
        /* Two values of the same enum compare by tag: load each tag (the i32
         * at struct index 0) and compare those scalars. */
        {
            const VatrType *lty = (const VatrType *)l->resolved;
            const VatrType *rty = (const VatrType *)r->resolved;
            if (op == VATR_TOK_EQEQ || op == VATR_TOK_NEQ) {
                if (lty && rty && lty->kind == VATR_TYPE_ENUM &&
                    rty->kind == VATR_TYPE_ENUM &&
                    lty->enum_def == rty->enum_def) {
                    LLVMTypeRef et = type_of(cg, lty);
                    LLVMTypeRef i32t = LLVMInt32TypeInContext(cg->ctx);
                    /* The enum operands are values; spill each to a scratch
                     * alloca so we can GEP to its tag (struct index 0). */
                    LLVMValueRef lslot = LLVMBuildAlloca(cg->b, et, "lslot");
                    LLVMValueRef rslot = LLVMBuildAlloca(cg->b, et, "rslot");
                    LLVMBuildStore(cg->b, lv, lslot);
                    LLVMBuildStore(cg->b, rvv, rslot);
                    LLVMValueRef lp =
                        LLVMBuildStructGEP2(cg->b, et, lslot, 0, "ltag");
                    LLVMValueRef rp =
                        LLVMBuildStructGEP2(cg->b, et, rslot, 0, "rtag");
                    lv = LLVMBuildLoad2(cg->b, i32t, lp, "ltagv");
                    rvv = LLVMBuildLoad2(cg->b, i32t, rp, "rtagv");
                    ip = op == VATR_TOK_EQEQ ? LLVMIntEQ : LLVMIntNE;
                    LLVMValueRef c = LLVMBuildICmp(cg->b, ip, lv, rvv, "cmp");
                    return LLVMBuildZExt(
                        cg->b, c, LLVMInt8TypeInContext(cg->ctx), "");
                }
            }
        }
        /* `ptr == 0` / `0 == ptr` null check: compare against a null pointer
         * of the pointer operand's type, not an i32 zero. */
        {
            const VatrType *lty = (const VatrType *)l->resolved;
            const VatrType *rty = (const VatrType *)r->resolved;
            if (lty && lty->kind == VATR_TYPE_PTR && r->kind == VATR_NODE_INT_LIT &&
                tok_to_u64(&r->u.int_lit.tok) == 0) {
                rvv = LLVMConstNull(type_of(cg, lty));
            } else if (rty && rty->kind == VATR_TYPE_PTR &&
                       l->kind == VATR_NODE_INT_LIT &&
                       tok_to_u64(&l->u.int_lit.tok) == 0) {
                lv = LLVMConstNull(type_of(cg, rty));
            }
        }
        if (is_float) {
            switch (op) {
            case VATR_TOK_EQEQ: fp = LLVMRealOEQ; break;
            case VATR_TOK_NEQ: fp = LLVMRealONE; break;
            case VATR_TOK_LT: fp = LLVMRealOLT; break;
            case VATR_TOK_LE: fp = LLVMRealOLE; break;
            case VATR_TOK_GT: fp = LLVMRealOGT; break;
            default: fp = LLVMRealOGE; break;
            }
            LLVMValueRef c = LLVMBuildFCmp(cg->b, fp, lv, rvv, "cmp");
            return LLVMBuildZExt(cg->b, c, LLVMInt8TypeInContext(cg->ctx), "");
        }
        switch (op) {
        case VATR_TOK_EQEQ: ip = LLVMIntEQ; break;
        case VATR_TOK_NEQ: ip = LLVMIntNE; break;
        case VATR_TOK_LT: ip = is_signed_type(((const VatrType *)l->resolved)->kind)
                              ? LLVMIntSLT : LLVMIntULT; break;
        case VATR_TOK_LE: ip = is_signed_type(((const VatrType *)l->resolved)->kind)
                              ? LLVMIntSLE : LLVMIntULE; break;
        case VATR_TOK_GT: ip = is_signed_type(((const VatrType *)l->resolved)->kind)
                              ? LLVMIntSGT : LLVMIntUGT; break;
        default: ip = is_signed_type(((const VatrType *)l->resolved)->kind)
                              ? LLVMIntSGE : LLVMIntUGE; break;
        }
        LLVMValueRef c = LLVMBuildICmp(cg->b, ip, lv, rvv, "cmp");
        return LLVMBuildZExt(cg->b, c, LLVMInt8TypeInContext(cg->ctx), "");
    }
    case VATR_TOK_ANDAND:
        return LLVMBuildAnd(cg->b, lv, rvv, "");
    case VATR_TOK_OROR:
        return LLVMBuildOr(cg->b, lv, rvv, "");
    default:
        break;
    }

    /* arithmetic / bitwise -> operand type */
    int signed_op = is_signed_type(((const VatrType *)l->resolved)->kind);
    int float_op = is_float_type(((const VatrType *)l->resolved)->kind);
    switch (op) {
    case VATR_TOK_PLUS:
        return float_op ? LLVMBuildFAdd(cg->b, lv, rvv, "")
                        : LLVMBuildAdd(cg->b, lv, rvv, "");
    case VATR_TOK_MINUS:
        return float_op ? LLVMBuildFSub(cg->b, lv, rvv, "")
                        : LLVMBuildSub(cg->b, lv, rvv, "");
    case VATR_TOK_STAR:
        return float_op ? LLVMBuildFMul(cg->b, lv, rvv, "")
                        : LLVMBuildMul(cg->b, lv, rvv, "");
    case VATR_TOK_SLASH:
        if (float_op) return LLVMBuildFDiv(cg->b, lv, rvv, "");
        return signed_op ? LLVMBuildSDiv(cg->b, lv, rvv, "")
                         : LLVMBuildUDiv(cg->b, lv, rvv, "");
    case VATR_TOK_PERCENT:
        if (float_op) return LLVMBuildFRem(cg->b, lv, rvv, "");
        return signed_op ? LLVMBuildSRem(cg->b, lv, rvv, "")
                         : LLVMBuildURem(cg->b, lv, rvv, "");
    case VATR_TOK_AMP: return LLVMBuildAnd(cg->b, lv, rvv, "");
    case VATR_TOK_PIPE: return LLVMBuildOr(cg->b, lv, rvv, "");
    case VATR_TOK_CARET: return LLVMBuildXor(cg->b, lv, rvv, "");
    case VATR_TOK_SHL: return LLVMBuildShl(cg->b, lv, rvv, "");
    case VATR_TOK_SHR:
        return signed_op ? LLVMBuildAShr(cg->b, lv, rvv, "")
                         : LLVMBuildLShr(cg->b, lv, rvv, "");
    default:
        cg_error(cg, node, "codegen: unsupported binary operator");
        return LLVMConstNull(type_of(cg, rt));
    }
}

static LLVMValueRef gen_unary(CG *cg, Scope *scope, const VatrNode *node) {
    const VatrTokenKind op = node->u.unary.op;
    LLVMValueRef v = gen_expr(cg, scope, node->u.unary.operand);
    const VatrType *t = (const VatrType *)node->u.unary.operand->resolved;
    const VatrType *rt = (const VatrType *)node->resolved;
    int float_op = is_float_type(t->kind);
    switch (op) {
    case VATR_TOK_MINUS:
        return float_op ? LLVMBuildFNeg(cg->b, v, "") : LLVMBuildNeg(cg->b, v, "");
    case VATR_TOK_PLUS:
        return v;
    case VATR_TOK_TILDE:
        return LLVMBuildNot(cg->b, v, "");
    case VATR_TOK_BANG: {
        LLVMValueRef c = as_cond(cg, v);
        LLVMValueRef zero1 = LLVMConstInt(LLVMInt1TypeInContext(cg->ctx), 0, 0);
        LLVMValueRef neg = LLVMBuildICmp(cg->b, LLVMIntEQ, c, zero1, "not");
        return LLVMBuildZExt(cg->b, neg, LLVMInt8TypeInContext(cg->ctx), "");
    }
    case VATR_TOK_STAR: {
        /* `*p`: load through the pointer. The operand is the pointer value. */
        LLVMTypeRef et = type_of(cg, rt); /* rt is the pointee type */
        return LLVMBuildLoad2(cg->b, et, v, "");
    }
    case VATR_TOK_AMP: {
        /* `&x`: address of an assignable lvalue. */
        LLVMValueRef addr = gen_lvalue(cg, scope, node->u.unary.operand);
        if (!addr) {
            cg_error(cg, node, "codegen: '&' operand has no address");
            return LLVMConstNull(type_of(cg, rt));
        }
        return addr;
    }
    default:
        cg_error(cg, node, "codegen: unsupported unary operator");
        return LLVMConstNull(type_of(cg, rt));
    }
}

static LLVMValueRef gen_call(CG *cg, Scope *scope, const VatrNode *node) {
    const VatrNode *callee = node->u.call.callee;
    if (callee->kind != VATR_NODE_IDENT) {
        cg_error(cg, node, "codegen: callee is not a function name");
        return NULL;
    }
    const VatrToken *nm = &callee->u.ident.name;
    /* layout intrinsics: emitted by pass3, no VatrFuncSig, zero args.
     * `__vatr_print` is a compiler builtin, not a layout intrinsic. */
    if (nm->length > 11 && strncmp(nm->start, "__vatr_", 7) == 0 &&
        !(nm->length == 12 && strncmp(nm->start, "__vatr_print", 12) == 0)) {
        LLVMValueRef fn = LLVMGetNamedFunction(cg->mod, tok_cstr(cg, nm));
        if (!fn) {
            cg_error(cg, node, "codegen: intrinsic has no LLVM declaration");
            return NULL;
        }
        LLVMTypeRef fnty = LLVMGetElementType(LLVMTypeOf(fn));
        return LLVMBuildCall2(cg->b, fnty, fn, NULL, 0, "");
    }
    const VatrFuncSig *sig =
        vatr_hir_func_sig(cg->hir, nm);
    if (!sig) {
        cg_error(cg, node, "codegen: unknown function");
        return NULL;
    }
    /* Compiler builtins are lowered to libc calls rather than being defined in
     * the module. `__vatr_print(byte*)` and `puts` print a NUL-terminated
     * string plus a newline; `malloc(u64)` allocates heap memory; `free(ptr)`
     * releases it. Each maps to the identically-named C runtime function. */
    if (sig->is_builtin) {
        LLVMTypeRef i8p = VATR_PTRTYPE(cg, LLVMInt8TypeInContext(cg->ctx), 0);
        LLVMTypeRef i32 = LLVMInt32TypeInContext(cg->ctx);
        LLVMTypeRef i64 = LLVMInt64TypeInContext(cg->ctx);
        LLVMTypeRef vo = LLVMVoidTypeInContext(cg->ctx);
        const char *libc_name;
        LLVMTypeRef fty;
        if (nm->length == 12 && strncmp(nm->start, "__vatr_print", 12) == 0) {
            libc_name = "puts";
            fty = LLVMFunctionType(i32, &i8p, 1, 0);
        } else if (nm->length == 4 && strncmp(nm->start, "puts", 4) == 0) {
            libc_name = "puts";
            fty = LLVMFunctionType(i32, &i8p, 1, 0);
        } else if (nm->length == 6 && strncmp(nm->start, "malloc", 6) == 0) {
            libc_name = "malloc";
            fty = LLVMFunctionType(i8p, &i64, 1, 0);
        } else if (nm->length == 4 && strncmp(nm->start, "free", 4) == 0) {
            libc_name = "free";
            fty = LLVMFunctionType(vo, &i8p, 1, 0);
        } else {
            cg_error(cg, node, "codegen: unknown builtin '%s'", tok_cstr(cg, nm));
            return NULL;
        }
        LLVMValueRef libc = LLVMGetNamedFunction(cg->mod, libc_name);
        if (!libc) libc = LLVMAddFunction(cg->mod, libc_name, fty);
        size_t n = node->u.call.args.count;
        LLVMValueRef *args = (LLVMValueRef *)vatr_arena_calloc(
            cg->scratch, n ? n : 1, sizeof(LLVMValueRef));
        for (size_t i = 0; i < n; i++) {
            LLVMValueRef av = gen_expr(cg, scope, node->u.call.args.items[i]);
            if (i < sig->param_count)
                av = cast_value(cg, av, (const VatrType *)node->u.call.args.items[i]->resolved,
                                sig->params[i]);
            args[i] = av;
        }
        LLVMTypeRef fnty = LLVMGetElementType(LLVMTypeOf(libc));
        return LLVMBuildCall2(cg->b, fnty, libc, args, (unsigned)n, "");
    }
    LLVMValueRef fn = LLVMGetNamedFunction(cg->mod,
                                            tok_cstr(cg, nm));
    if (!fn) {
        cg_error(cg, node, "codegen: function has no LLVM declaration");
        return NULL;
    }
    size_t n = node->u.call.args.count;
    LLVMValueRef *args = (LLVMValueRef *)vatr_arena_calloc(
        cg->scratch, n ? n : 1, sizeof(LLVMValueRef));
    for (size_t i = 0; i < n; i++) {
        const VatrNode *a = node->u.call.args.items[i];
        LLVMValueRef av = gen_expr(cg, scope, a);
        if (i < sig->param_count) {
            av = cast_value(cg, av, (const VatrType *)a->resolved,
                            sig->params[i]);
        }
        args[i] = av;
    }
    /* LLVMTypeOf(fn) yields pointer-to-function; LLVMBuildCall2 needs the
     * FunctionType itself (LLVMGetElementType unwraps the pointer). */
    LLVMTypeRef fnty = LLVMGetElementType(LLVMTypeOf(fn));
    return LLVMBuildCall2(cg->b, fnty, fn, args, (unsigned)n, "");
}

/* ======================================================================= */
/* Parallel runtime: spawn / sync / parallel_for lowered to pthreads        */
/* ======================================================================= */

static void gen_stmt(CG *cg, Scope *scope, const VatrNode *node);
static int block_terminated(LLVMBasicBlockRef bb);

static void declare_parallel_runtime(CG *cg) {
    LLVMTypeRef i64 = LLVMInt64TypeInContext(cg->ctx);
    LLVMTypeRef i32 = LLVMInt32TypeInContext(cg->ctx);
    LLVMTypeRef i8p = VATR_PTRTYPE(cg, LLVMInt8TypeInContext(cg->ctx), 0);
    LLVMTypeRef i64p = VATR_PTRTYPE(cg, i64, 0);
    /* int pthread_create(pthread_t*, const pthread_attr_t*,
     *                    void*(*)(void*), void*); */
    if (!LLVMGetNamedFunction(cg->mod, "pthread_create")) {
        LLVMTypeRef ft = LLVMFunctionType(
            i32, (LLVMTypeRef[]){i64p, i8p, i8p, i8p}, 4, 0);
        LLVMAddFunction(cg->mod, "pthread_create", ft);
    }
    /* int pthread_join(pthread_t, void**); */
    if (!LLVMGetNamedFunction(cg->mod, "pthread_join")) {
        LLVMTypeRef ft =
            LLVMFunctionType(i32, (LLVMTypeRef[]){i64, i8p}, 2, 0);
        LLVMAddFunction(cg->mod, "pthread_join", ft);
    }
    /* void* malloc(size_t);  void free(void*); */
    if (!LLVMGetNamedFunction(cg->mod, "malloc")) {
        LLVMTypeRef ft = LLVMFunctionType(i8p, (LLVMTypeRef[]){i64}, 1, 0);
        LLVMAddFunction(cg->mod, "malloc", ft);
    }
    if (!LLVMGetNamedFunction(cg->mod, "free")) {
        LLVMTypeRef ft =
            LLVMFunctionType(LLVMVoidTypeInContext(cg->ctx),
                             (LLVMTypeRef[]){i8p}, 1, 0);
        LLVMAddFunction(cg->mod, "free", ft);
    }
    /* long sysconf(int); -- default thread count = CPU count */
    if (!LLVMGetNamedFunction(cg->mod, "sysconf")) {
        LLVMTypeRef ft = LLVMFunctionType(i64, (LLVMTypeRef[]){i32}, 1, 0);
        LLVMAddFunction(cg->mod, "sysconf", ft);
    }
}

/* ---- spawn: pack the call's args, run the call in a new pthread, and
 * return the thread handle (i64). -------------------------------------- */
static LLVMValueRef gen_spawn(CG *cg, Scope *scope, const VatrNode *node) {
    declare_parallel_runtime(cg);
    LLVMTypeRef i64 = LLVMInt64TypeInContext(cg->ctx);
    LLVMTypeRef i8p = VATR_PTRTYPE(cg, LLVMInt8TypeInContext(cg->ctx), 0);

    const VatrNode *call = node->u.spawn.call;
    if (call->kind != VATR_NODE_CALL ||
        call->u.call.callee->kind != VATR_NODE_IDENT) {
        cg_error(cg, node, "spawn requires a function call");
        return LLVMConstNull(i64);
    }
    const VatrToken *nm = &call->u.call.callee->u.ident.name;
    const VatrFuncSig *sig = vatr_hir_func_sig(cg->hir, nm);
    if (!sig) {
        cg_error(cg, node, "spawn: unknown function");
        return LLVMConstNull(i64);
    }
    size_t nargs = call->u.call.args.count;

    /* Pack the args at their *parameter* types (the call widens/narrows each
     * argument to the parameter type, so the struct field must match). */
    LLVMTypeRef *elems =
        vatr_arena_calloc(cg->scratch, nargs ? nargs : 1, sizeof(LLVMTypeRef));
    for (size_t i = 0; i < nargs; i++)
        elems[i] = type_of(cg, sig->params[i]);
    LLVMTypeRef st =
        LLVMStructTypeInContext(cg->ctx, elems, (unsigned)nargs, 0);

    /* Build the wrapper with its own insert point; the parent code below is
     * emitted back into the enclosing function. */
    LLVMBasicBlockRef saved_block = LLVMGetInsertBlock(cg->b);
    char wname[64];
    snprintf(wname, sizeof(wname), "__vatr_spawn_%d", cg->spawn_seq++);
    LLVMTypeRef wft = LLVMFunctionType(i8p, (LLVMTypeRef[]){i8p}, 1, 0);
    LLVMValueRef wrapper = LLVMAddFunction(cg->mod, wname, wft);
    LLVMBasicBlockRef wbb =
        LLVMAppendBasicBlockInContext(cg->ctx, wrapper, "entry");
    LLVMPositionBuilderAtEnd(cg->b, wbb);
    LLVMValueRef warg = LLVMGetParam(wrapper, 0);
    LLVMValueRef sp =
        LLVMBuildBitCast(cg->b, warg, VATR_PTRTYPE(cg, st, 0), "");

    LLVMValueRef *cargs = vatr_arena_calloc(cg->scratch, nargs ? nargs : 1,
                                            sizeof(LLVMValueRef));
    for (size_t i = 0; i < nargs; i++) {
        LLVMValueRef g = LLVMBuildStructGEP2(cg->b, st, sp, (unsigned)i, "");
        cargs[i] = LLVMBuildLoad2(cg->b, elems[i], g, "");
    }
    LLVMValueRef fn = LLVMGetNamedFunction(cg->mod, tok_cstr(cg, nm));
    if (!fn) {
        cg_error(cg, node, "spawn: function has no LLVM declaration");
        return LLVMConstNull(i64);
    }
    LLVMTypeRef fnty = LLVMGetElementType(LLVMTypeOf(fn));
    (void)LLVMBuildCall2(cg->b, fnty, fn, cargs, (unsigned)nargs, "");
    LLVMValueRef freefn = LLVMGetNamedFunction(cg->mod, "free");
    LLVMTypeRef freefty = LLVMGetElementType(LLVMTypeOf(freefn));
    (void)LLVMBuildCall2(cg->b, freefty, freefn, (LLVMValueRef[]){warg}, 1, "");
    LLVMBuildRet(cg->b, LLVMConstNull(i8p));

    /* parent: malloc args struct, store evaluated args, create the thread */
    LLVMPositionBuilderAtEnd(cg->b, saved_block);
    LLVMValueRef mallocfn = LLVMGetNamedFunction(cg->mod, "malloc");
    LLVMTypeRef mallocfty = LLVMGetElementType(LLVMTypeOf(mallocfn));
    size_t sz = (size_t)LLVMStoreSizeOfType(LLVMGetModuleDataLayout(cg->mod),
                                            st);
    LLVMValueRef slot = LLVMBuildCall2(
        cg->b, mallocfty, mallocfn,
        (LLVMValueRef[]){LLVMConstInt(i64, (uint64_t)sz, 0)}, 1, "");
    LLVMValueRef sp2 =
        LLVMBuildBitCast(cg->b, slot, VATR_PTRTYPE(cg, st, 0), "");
    for (size_t i = 0; i < nargs; i++) {
        const VatrNode *a = call->u.call.args.items[i];
        LLVMValueRef av = gen_expr(cg, scope, a);
        if (i < sig->param_count)
            av = cast_value(cg, av, (const VatrType *)a->resolved,
                            sig->params[i]);
        LLVMValueRef g = LLVMBuildStructGEP2(cg->b, st, sp2, (unsigned)i, "");
        LLVMBuildStore(cg->b, av, g);
    }
    LLVMValueRef th = LLVMBuildAlloca(cg->b, i64, "spawn_handle");
    LLVMValueRef pcreat = LLVMGetNamedFunction(cg->mod, "pthread_create");
    LLVMTypeRef pfty = LLVMGetElementType(LLVMTypeOf(pcreat));
    LLVMValueRef wptr = LLVMBuildBitCast(cg->b, wrapper, i8p, "");
    (void)LLVMBuildCall2(
        cg->b, pfty, pcreat,
        (LLVMValueRef[]){th, LLVMConstNull(i8p), wptr, slot}, 4, "");
    return LLVMBuildLoad2(cg->b, i64, th, "");
}

/* ---- sync handle: pthread_join. ------------------------------------- */
static LLVMValueRef gen_sync(CG *cg, Scope *scope, const VatrNode *node) {
    declare_parallel_runtime(cg);
    LLVMValueRef h = gen_expr(cg, scope, node->u.sync.handle);
    LLVMTypeRef i8p = VATR_PTRTYPE(cg, LLVMInt8TypeInContext(cg->ctx), 0);
    LLVMValueRef pjoin = LLVMGetNamedFunction(cg->mod, "pthread_join");
    LLVMTypeRef pfty = LLVMGetElementType(LLVMTypeOf(pjoin));
    (void)LLVMBuildCall2(cg->b, pfty, pjoin,
                         (LLVMValueRef[]){h, LLVMConstNull(i8p)}, 2, "");
    return LLVMConstNull(LLVMInt32TypeInContext(cg->ctx));
}

/* ---- free-variable capture analysis for parallel_for bodies ---------- */

typedef struct {
    VatrToken name;
    const VatrType *type;
} CapturedVar;
typedef struct {
    CapturedVar *v;
    size_t n, cap;
} CapturedList;

/* Stack of lexically-declared names (one frame per scope), used to decide
 * whether an identifier is local to the worker or must be captured. */
typedef struct {
    VatrToken *names;
    size_t n, cap;
    size_t *frames;
    size_t fn, fcap;
} DeclStack;

static void ds_push(DeclStack *d, VatrArena *a) {
    if (d->fn == d->fcap) {
        size_t nc = d->fcap ? d->fcap * 2 : 8;
        size_t *nf = vatr_arena_alloc(a, nc * sizeof(size_t));
        if (d->fn) memcpy(nf, d->frames, d->fn * sizeof(size_t));
        d->frames = nf;
        d->fcap = nc;
    }
    d->frames[d->fn++] = d->n;
}
static void ds_pop(DeclStack *d) { d->n = d->frames[--d->fn]; }
static int ds_has(DeclStack *d, const VatrToken *name) {
    for (size_t i = 0; i < d->n; i++)
        if (name_eq(&d->names[i], name)) return 1;
    return 0;
}
static void ds_declare(DeclStack *d, const VatrToken *name, VatrArena *a) {
    if (ds_has(d, name)) return;
    if (d->n == d->cap) {
        size_t nc = d->cap ? d->cap * 2 : 8;
        VatrToken *nn = vatr_arena_alloc(a, nc * sizeof(VatrToken));
        if (d->n) memcpy(nn, d->names, d->n * sizeof(VatrToken));
        d->names = nn;
        d->cap = nc;
    }
    d->names[d->n++] = *name;
}
static void cap_add(CG *cg, CapturedList *cl, const VatrNode *ident,
                    const VatrToken *name) {
    for (size_t i = 0; i < cl->n; i++)
        if (name_eq(&cl->v[i].name, name)) return;
    if (cl->n == cl->cap) {
        size_t nc = cl->cap ? cl->cap * 2 : 8;
        CapturedVar *nv =
            vatr_arena_alloc(cg->scratch, nc * sizeof(CapturedVar));
        if (cl->n) memcpy(nv, cl->v, cl->n * sizeof(CapturedVar));
        cl->v = nv;
        cl->cap = nc;
    }
    cl->v[cl->n].name = *name;
    cl->v[cl->n].type = (const VatrType *)ident->resolved;
    cl->n++;
}

static void collect_idents(CG *cg, CapturedList *cl, const VatrNode *node,
                           DeclStack *ds) {
    if (!node) return;
    switch (node->kind) {
    case VATR_NODE_IDENT:
        if (!ds_has(ds, &node->u.ident.name))
            cap_add(cg, cl, node, &node->u.ident.name);
        return;
    case VATR_NODE_INT_LIT:
    case VATR_NODE_FLOAT_LIT:
    case VATR_NODE_BOOL_LIT:
    case VATR_NODE_STRING_LIT:
        return;
    case VATR_NODE_BINARY:
        collect_idents(cg, cl, node->u.binary.lhs, ds);
        collect_idents(cg, cl, node->u.binary.rhs, ds);
        return;
    case VATR_NODE_UNARY:
        collect_idents(cg, cl, node->u.unary.operand, ds);
        return;
    case VATR_NODE_CALL:
        collect_idents(cg, cl, node->u.call.callee, ds);
        for (size_t i = 0; i < node->u.call.args.count; i++)
            collect_idents(cg, cl, node->u.call.args.items[i], ds);
        return;
    case VATR_NODE_ENUM_CTOR:
        for (size_t i = 0; i < node->u.enum_ctor.args.count; i++)
            collect_idents(cg, cl, node->u.enum_ctor.args.items[i], ds);
        return;
    case VATR_NODE_MATCH:
        collect_idents(cg, cl, node->u.match.subject, ds);
        ds_push(ds, cg->scratch);
        for (size_t i = 0; i < node->u.match.arms.count; i++) {
            const VatrNode *arm = node->u.match.arms.items[i];
            if (!arm->u.match_arm.is_wildcard) {
                for (size_t j = 0; j < arm->u.match_arm.bindings.count; j++) {
                    const VatrNode *b = arm->u.match_arm.bindings.items[j];
                    ds_declare(ds, &b->u.ident.name, cg->scratch);
                }
            }
            collect_idents(cg, cl, arm->u.match_arm.body, ds);
        }
        ds_pop(ds);
        return;
    case VATR_NODE_FIELD:
        collect_idents(cg, cl, node->u.field.base, ds);
        return;
    case VATR_NODE_INDEX:
        collect_idents(cg, cl, node->u.index.base, ds);
        collect_idents(cg, cl, node->u.index.index, ds);
        return;
    case VATR_NODE_SPAWN:
        collect_idents(cg, cl, node->u.spawn.call, ds);
        return;
    case VATR_NODE_SYNC:
        collect_idents(cg, cl, node->u.sync.handle, ds);
        return;
    case VATR_NODE_LET:
        collect_idents(cg, cl, node->u.let.init, ds);
        ds_declare(ds, &node->u.let.name, cg->scratch);
        return;
    case VATR_NODE_RETURN:
        collect_idents(cg, cl, node->u.ret.value, ds);
        return;
    case VATR_NODE_EXPR_STMT:
        collect_idents(cg, cl, node->u.expr_stmt.expr, ds);
        return;
    case VATR_NODE_IF:
        collect_idents(cg, cl, node->u.if_stmt.cond, ds);
        ds_push(ds, cg->scratch);
        for (size_t i = 0; i < node->u.if_stmt.then_body->u.block.stmts.count;
             i++)
            collect_idents(cg, cl,
                           node->u.if_stmt.then_body->u.block.stmts.items[i],
                           ds);
        if (node->u.if_stmt.else_body)
            collect_idents(cg, cl, node->u.if_stmt.else_body, ds);
        ds_pop(ds);
        return;
    case VATR_NODE_WHILE:
        collect_idents(cg, cl, node->u.while_stmt.cond, ds);
        ds_push(ds, cg->scratch);
        for (size_t i = 0; i < node->u.while_stmt.body->u.block.stmts.count; i++)
            collect_idents(cg, cl, node->u.while_stmt.body->u.block.stmts.items[i],
                           ds);
        ds_pop(ds);
        return;
    case VATR_NODE_FOR:
        ds_push(ds, cg->scratch);
        if (node->u.for_stmt.init)
            collect_idents(cg, cl, node->u.for_stmt.init, ds);
        collect_idents(cg, cl, node->u.for_stmt.cond, ds);
        collect_idents(cg, cl, node->u.for_stmt.step, ds);
        for (size_t i = 0; i < node->u.for_stmt.body->u.block.stmts.count; i++)
            collect_idents(cg, cl, node->u.for_stmt.body->u.block.stmts.items[i],
                           ds);
        ds_pop(ds);
        return;
    case VATR_NODE_BLOCK:
        ds_push(ds, cg->scratch);
        for (size_t i = 0; i < node->u.block.stmts.count; i++)
            collect_idents(cg, cl, node->u.block.stmts.items[i], ds);
        ds_pop(ds);
        return;
    case VATR_NODE_PARALLEL_FOR:
        collect_idents(cg, cl, node->u.parallel_for.start, ds);
        collect_idents(cg, cl, node->u.parallel_for.end, ds);
        ds_push(ds, cg->scratch);
        ds_declare(ds, &node->u.parallel_for.var, cg->scratch);
        for (size_t i = 0;
             i < node->u.parallel_for.body->u.block.stmts.count; i++)
            collect_idents(cg, cl,
                           node->u.parallel_for.body->u.block.stmts.items[i],
                           ds);
        ds_pop(ds);
        return;
    default:
        return;
    }
}

/* ---- parallel_for: split [start,end) across M threads, join all. ----- */
static void gen_parallel_for(CG *cg, Scope *scope, const VatrNode *node) {
    declare_parallel_runtime(cg);
    LLVMTypeRef i64 = LLVMInt64TypeInContext(cg->ctx);
    LLVMTypeRef i32 = LLVMInt32TypeInContext(cg->ctx);
    LLVMTypeRef i8p = VATR_PTRTYPE(cg, LLVMInt8TypeInContext(cg->ctx), 0);

    /* 1. collect captures (outer vars referenced by the body) */
    CapturedList cl;
    memset(&cl, 0, sizeof(cl));
    DeclStack ds;
    memset(&ds, 0, sizeof(ds));
    ds_push(&ds, cg->scratch);
    ds_declare(&ds, &node->u.parallel_for.var, cg->scratch);
    for (size_t i = 0; i < node->u.parallel_for.body->u.block.stmts.count; i++)
        collect_idents(cg, &cl,
                       node->u.parallel_for.body->u.block.stmts.items[i], &ds);
    ds_pop(&ds);

    /* 2. args struct {i64 start, i64 end, T0* c0, T1* c1, ...} */
    size_t nf = 2 + cl.n;
    LLVMTypeRef *elems = vatr_arena_alloc(cg->scratch, nf * sizeof(LLVMTypeRef));
    elems[0] = i64;
    elems[1] = i64;
    for (size_t i = 0; i < cl.n; i++)
        elems[2 + i] = VATR_PTRTYPE(cg, type_of(cg, cl.v[i].type), 0);
    LLVMTypeRef st = LLVMStructTypeInContext(cg->ctx, elems, (unsigned)nf, 0);

    /* 3. worker function (built with its own insert point; the parent code
     * below is emitted back into the enclosing function) */
    LLVMBasicBlockRef saved_block = LLVMGetInsertBlock(cg->b);
    char wname[64];
    snprintf(wname, sizeof(wname), "__vatr_pf_%d", cg->pf_seq++);
    LLVMTypeRef wft = LLVMFunctionType(i8p, (LLVMTypeRef[]){i8p}, 1, 0);
    LLVMValueRef wfn = LLVMAddFunction(cg->mod, wname, wft);
    LLVMBasicBlockRef wbb =
        LLVMAppendBasicBlockInContext(cg->ctx, wfn, "entry");
    LLVMPositionBuilderAtEnd(cg->b, wbb);
    LLVMValueRef warg = LLVMGetParam(wfn, 0);
    LLVMValueRef sp = LLVMBuildBitCast(cg->b, warg, VATR_PTRTYPE(cg, st, 0), "");

    LLVMValueRef g0 = LLVMBuildStructGEP2(cg->b, st, sp, 0, "");
    LLVMValueRef g1 = LLVMBuildStructGEP2(cg->b, st, sp, 1, "");
    LLVMValueRef chunk_start = LLVMBuildLoad2(cg->b, i64, g0, "");
    LLVMValueRef chunk_end = LLVMBuildLoad2(cg->b, i64, g1, "");

    /* loop variable slot */
    LLVMValueRef iv_slot = LLVMBuildAlloca(
        cg->b, i64, tok_cstr(cg, &node->u.parallel_for.var));
    Scope wscope;
    memset(&wscope, 0, sizeof(wscope));
    scope_declare(cg, &wscope, &node->u.parallel_for.var, iv_slot);

    /* captured variables -> indirect (pointer to parent slot) */
    for (size_t i = 0; i < cl.n; i++) {
        LLVMValueRef gp = LLVMBuildStructGEP2(cg->b, st, sp, (unsigned)(2 + i),
                                              "");
        LLVMValueRef cap_ptr = LLVMBuildLoad2(
            cg->b, VATR_PTRTYPE(cg, type_of(cg, cl.v[i].type), 0), gp, "");
        LLVMValueRef pslot =
            LLVMBuildAlloca(cg->b, VATR_PTRTYPE(cg, type_of(cg, cl.v[i].type), 0),
                            "");
        LLVMBuildStore(cg->b, cap_ptr, pslot);
        scope_declare_indirect(cg, &wscope, &cl.v[i].name, pslot);
    }

    /* for (i = start; i < end; i++) { body } */
    LLVMBasicBlockRef cond_b = LLVMAppendBasicBlockInContext(cg->ctx, wfn, "cond");
    LLVMBasicBlockRef body_b = LLVMAppendBasicBlockInContext(cg->ctx, wfn, "body");
    LLVMBasicBlockRef done_b = LLVMAppendBasicBlockInContext(cg->ctx, wfn, "done");
    LLVMBuildStore(cg->b, chunk_start, iv_slot);
    LLVMBuildBr(cg->b, cond_b);
    LLVMPositionBuilderAtEnd(cg->b, cond_b);
    LLVMValueRef iv = LLVMBuildLoad2(cg->b, i64, iv_slot, "");
    LLVMValueRef cmp = LLVMBuildICmp(cg->b, LLVMIntSLT, iv, chunk_end, "");
    LLVMBuildCondBr(cg->b, cmp, body_b, done_b);
    LLVMPositionBuilderAtEnd(cg->b, body_b);
    for (size_t i = 0; i < node->u.parallel_for.body->u.block.stmts.count; i++)
        gen_stmt(cg, &wscope, node->u.parallel_for.body->u.block.stmts.items[i]);
    if (!block_terminated(body_b)) {
        LLVMValueRef iv2 = LLVMBuildLoad2(cg->b, i64, iv_slot, "");
        LLVMValueRef one = LLVMConstInt(i64, 1, 0);
        LLVMValueRef nxt = LLVMBuildAdd(cg->b, iv2, one, "");
        LLVMBuildStore(cg->b, nxt, iv_slot);
        LLVMBuildBr(cg->b, cond_b);
    }
    LLVMPositionBuilderAtEnd(cg->b, done_b);
    LLVMValueRef freefn0 = LLVMGetNamedFunction(cg->mod, "free");
    LLVMTypeRef freefty0 = LLVMGetElementType(LLVMTypeOf(freefn0));
    (void)LLVMBuildCall2(cg->b, freefty0, freefn0,
                         (LLVMValueRef[]){warg}, 1, "");
    LLVMBuildRet(cg->b, LLVMConstNull(i8p));

    /* 4. parent: compute range, choose M, spawn + join */
    LLVMPositionBuilderAtEnd(cg->b, saved_block);
    LLVMValueRef lo = gen_expr(cg, scope, node->u.parallel_for.start);
    LLVMValueRef hi = gen_expr(cg, scope, node->u.parallel_for.end);
    /* extend to i64 only when narrower (bounds may already be i64) */
    if (LLVMTypeOf(lo) != i64)
        lo = LLVMBuildSExt(cg->b, lo, i64, "");
    if (LLVMTypeOf(hi) != i64)
        hi = LLVMBuildSExt(cg->b, hi, i64, "");
    LLVMValueRef n = LLVMBuildSub(cg->b, hi, lo, "");
    LLVMValueRef zero = LLVMConstInt(i64, 0, 0);
    LLVMValueRef one = LLVMConstInt(i64, 1, 0);

    /* M = clamp(sysconf(_SC_NPROCESSORS_ONLN=84), 1, 16), then cap by N */
    LLVMValueRef sysconf_fn = LLVMGetNamedFunction(cg->mod, "sysconf");
    LLVMTypeRef sysfty = LLVMGetElementType(LLVMTypeOf(sysconf_fn));
    LLVMValueRef ncpu = LLVMBuildCall2(
        cg->b, sysfty, sysconf_fn,
        (LLVMValueRef[]){LLVMConstInt(i32, 84, 0)}, 1, "");
    LLVMValueRef m = ncpu; /* sysconf returns long == i64 */
    LLVMValueRef maxm = LLVMConstInt(i64, 16, 0);
    m = LLVMBuildSelect(cg->b,
                        LLVMBuildICmp(cg->b, LLVMIntSGT, m, maxm, ""), maxm, m,
                        "");
    m = LLVMBuildSelect(cg->b,
                        LLVMBuildICmp(cg->b, LLVMIntSGT, m, one, ""), m, one,
                        "");
    LLVMValueRef npos = LLVMBuildSelect(cg->b,
                                        LLVMBuildICmp(cg->b, LLVMIntSGT, n, zero, ""),
                                        n, one, "");
    m = LLVMBuildSelect(cg->b,
                        LLVMBuildICmp(cg->b, LLVMIntSGT, m, npos, ""), npos, m,
                        "");
    LLVMValueRef rem = LLVMBuildSRem(cg->b, n, m, "");
    /* threads array: alloca i64[Mmax] where Mmax=16 (loop bound is runtime m) */
    LLVMValueRef threads = LLVMBuildAlloca(cg->b, VATR_ARRTYPE(i64, 16), "pf_threads");

    LLVMValueRef pcreat = LLVMGetNamedFunction(cg->mod, "pthread_create");
    LLVMTypeRef pfty = LLVMGetElementType(LLVMTypeOf(pcreat));
    LLVMValueRef mallocfn = LLVMGetNamedFunction(cg->mod, "malloc");
    LLVMTypeRef mallocfty = LLVMGetElementType(LLVMTypeOf(mallocfn));
    size_t sz = (size_t)LLVMStoreSizeOfType(LLVMGetModuleDataLayout(cg->mod), st);

    /* for (k = 0; k < m; k++) { spawn chunk k } */
    LLVMValueRef k = LLVMBuildAlloca(cg->b, i64, "pf_k");
    LLVMBuildStore(cg->b, zero, k);
    LLVMBasicBlockRef kcond =
        LLVMAppendBasicBlockInContext(cg->ctx, cg->cur_fn, "pf.kcond");
    LLVMBasicBlockRef kbody =
        LLVMAppendBasicBlockInContext(cg->ctx, cg->cur_fn, "pf.kbody");
    LLVMBasicBlockRef kdone =
        LLVMAppendBasicBlockInContext(cg->ctx, cg->cur_fn, "pf.kdone");
    LLVMBuildBr(cg->b, kcond);
    LLVMPositionBuilderAtEnd(cg->b, kcond);
    LLVMValueRef kv = LLVMBuildLoad2(cg->b, i64, k, "");
    LLVMValueRef klt = LLVMBuildICmp(cg->b, LLVMIntSLT, kv, m, "");
    LLVMBuildCondBr(cg->b, klt, kbody, kdone);
    LLVMPositionBuilderAtEnd(cg->b, kbody);

    /* start_k = lo + k*chunk + min(k, rem); end_k = start_k + chunk + (k<rem) */
    LLVMValueRef chunk = LLVMBuildSDiv(cg->b, n, m, "");
    LLVMValueRef klt_rem = LLVMBuildICmp(cg->b, LLVMIntSLT, kv, rem, "");
    LLVMValueRef extra = LLVMBuildZExt(cg->b, klt_rem, i64, "");
    LLVMValueRef min_k_rem =
        LLVMBuildSelect(cg->b, klt_rem, kv, rem, "");
    LLVMValueRef kstart = LLVMBuildAdd(
        cg->b, lo, LLVMBuildAdd(cg->b, LLVMBuildMul(cg->b, kv, chunk, ""),
                                min_k_rem, ""),
        "");
    LLVMValueRef kend =
        LLVMBuildAdd(cg->b, LLVMBuildAdd(cg->b, kstart, chunk, ""), extra, "");
    /* last thread always reaches hi */
    LLVMValueRef last =
        LLVMBuildICmp(cg->b, LLVMIntEQ, LLVMBuildAdd(cg->b, kv, one, ""), m, "");
    LLVMValueRef kend2 = LLVMBuildSelect(cg->b, last, hi, kend, "");
    /* slot = malloc(st); store start/end/caps */
    LLVMValueRef slot = LLVMBuildCall2(cg->b, mallocfty, mallocfn, (LLVMValueRef[]){LLVMConstInt(i64, (uint64_t)sz, 0)}, 1, "");
    LLVMValueRef sp3 = LLVMBuildBitCast(cg->b, slot, VATR_PTRTYPE(cg, st, 0), "");
    LLVMValueRef sg0 = LLVMBuildStructGEP2(cg->b, st, sp3, 0, "");
    LLVMValueRef sg1 = LLVMBuildStructGEP2(cg->b, st, sp3, 1, "");
    LLVMBuildStore(cg->b, kstart, sg0);
    LLVMBuildStore(cg->b, kend2, sg1);
    for (size_t i = 0; i < cl.n; i++) {
        Bind *cb = scope_find(cg, scope, &cl.v[i].name);
        if (!cb) {
            cg_error(cg, node, "parallel_for: captured var not in scope");
            LLVMBuildRet(cg->b, LLVMConstNull(i8p));
            return;
        }
        LLVMValueRef cg_ = LLVMBuildStructGEP2(cg->b, st, sp3, (unsigned)(2 + i), "");
        LLVMBuildStore(cg->b, cb->alloca, cg_);
    }
    /* pthread_create(&threads[k], NULL, wrapper, slot) */
    LLVMValueRef tslot = LLVMBuildGEP2(cg->b, VATR_ARRTYPE(i64, 16), threads, (LLVMValueRef[]){zero, kv}, 2, "");
    LLVMValueRef wptr = LLVMBuildBitCast(cg->b, wfn, i8p, "");
    (void)LLVMBuildCall2(cg->b, pfty, pcreat, (LLVMValueRef[]){tslot, LLVMConstNull(i8p), wptr, slot}, 4, "");
    /* k++ */
    LLVMValueRef kv2 = LLVMBuildLoad2(cg->b, i64, k, "");
    LLVMBuildStore(cg->b, LLVMBuildAdd(cg->b, kv2, one, ""), k);
    LLVMBuildBr(cg->b, kcond);
    LLVMPositionBuilderAtEnd(cg->b, kdone);

    /* join all */
    LLVMValueRef pjoin = LLVMGetNamedFunction(cg->mod, "pthread_join");
    LLVMTypeRef jfty = LLVMGetElementType(LLVMTypeOf(pjoin));
    LLVMValueRef j = LLVMBuildAlloca(cg->b, i64, "pf_j");
    LLVMBuildStore(cg->b, zero, j);
    LLVMBasicBlockRef jcond = LLVMAppendBasicBlockInContext(cg->ctx, cg->cur_fn, "pf.jcond");
    LLVMBasicBlockRef jbody = LLVMAppendBasicBlockInContext(cg->ctx, cg->cur_fn, "pf.jbody");
    LLVMBasicBlockRef jdone = LLVMAppendBasicBlockInContext(cg->ctx, cg->cur_fn, "pf.jdone");
    LLVMBuildBr(cg->b, jcond);
    LLVMPositionBuilderAtEnd(cg->b, jcond);
    LLVMValueRef jv = LLVMBuildLoad2(cg->b, i64, j, "");
    LLVMValueRef jlt = LLVMBuildICmp(cg->b, LLVMIntSLT, jv, m, "");
    LLVMBuildCondBr(cg->b, jlt, jbody, jdone);
    LLVMPositionBuilderAtEnd(cg->b, jbody);
    LLVMValueRef jt = LLVMBuildGEP2(cg->b, VATR_ARRTYPE(i64, 16), threads, (LLVMValueRef[]){zero, jv}, 2, "");
    LLVMValueRef jh = LLVMBuildLoad2(cg->b, i64, jt, "");
    (void)LLVMBuildCall2(cg->b, jfty, pjoin, (LLVMValueRef[]){jh, LLVMConstNull(i8p)}, 2, "");
    LLVMValueRef jv2 = LLVMBuildLoad2(cg->b, i64, j, "");
    LLVMBuildStore(cg->b, LLVMBuildAdd(cg->b, jv2, one, ""), j);
    LLVMBuildBr(cg->b, jcond);
    LLVMPositionBuilderAtEnd(cg->b, jdone);
}

/* Address of a base expression that is itself an lvalue (local ident or a
 * nested field/index): use its address directly so writes reach the original
 * slot. For any other expression (e.g. a call), spill the loaded value. */
static LLVMValueRef gen_base_addr(CG *cg, Scope *scope, const VatrNode *base,
                                  LLVMTypeRef slot_type) {
    if (base->kind == VATR_NODE_IDENT) {
        Bind *b = scope_find(cg, scope, &base->u.ident.name);
        if (b) {
            if (b->indirect) {
                return LLVMBuildLoad2(cg->b, VATR_PTRTYPE(cg, slot_type, 0),
                                      b->alloca, "");
            }
            return b->alloca;
        }
    }
    if (base->kind == VATR_NODE_FIELD || base->kind == VATR_NODE_INDEX) {
        LLVMValueRef p = gen_lvalue(cg, scope, base);
        if (p) return p;
    }
    /* fallback: load-and-copy to a fresh stack slot */
    LLVMValueRef v = gen_expr(cg, scope, base);
    LLVMValueRef slot = LLVMBuildAlloca(cg->b, slot_type, "");
    LLVMBuildStore(cg->b, v, slot);
    return slot;
}

/* Generate the address of an assignable lvalue (field/index). */
static LLVMValueRef gen_lvalue(CG *cg, Scope *scope, const VatrNode *node) {
    if (node->kind == VATR_NODE_IDENT) {
        Bind *b = scope_find(cg, scope, &node->u.ident.name);
        if (!b) {
            cg_error(cg, node, "codegen: undefined identifier");
            return NULL;
        }
        if (b->indirect) {
            /* the alloca holds a pointer to the real slot; that pointer IS the
             * address of the captured variable. */
            LLVMTypeRef ty =
                type_of(cg, (const VatrType *)node->resolved);
            return LLVMBuildLoad2(cg->b, VATR_PTRTYPE(cg, ty, 0), b->alloca, "");
        }
        return b->alloca;
    }
    if (node->kind == VATR_NODE_FIELD) {
        const VatrNode *base = node->u.field.base;
        const VatrType *bt = (const VatrType *)base->resolved;
        const VatrStructDef *def = NULL;
        LLVMValueRef base_ptr = NULL;
        if (node->u.field.via_arrow) {
            base_ptr = gen_expr(cg, scope, base);
            if (bt && bt->kind == VATR_TYPE_PTR) def = bt->elem->struct_def;
        } else {
            if (bt && bt->kind == VATR_TYPE_STRUCT) def = bt->struct_def;
            LLVMTypeRef st = def ? type_of(cg, (const VatrType *)bt) : NULL;
            base_ptr = gen_base_addr(cg, scope, base, st);
        }
        if (!def) {
            cg_error(cg, node, "codegen: field base is not a struct");
            return NULL;
        }
        StructEntry *se = get_struct_entry(cg, def);
        build_struct_body(cg, se);
        size_t idx = 0;
        int found = 0;
        for (size_t i = 0; i < def->field_count; i++) {
            if (name_eq(&def->fields[i].name, &node->u.field.field)) {
                idx = se->field_elem[i];
                found = 1;
                break;
            }
        }
        if (!found) {
            cg_error(cg, node, "codegen: struct has no such field");
            return NULL;
        }
        LLVMValueRef idx0 = LLVMConstInt(LLVMInt32TypeInContext(cg->ctx), 0, 0);
        LLVMValueRef idx1 =
            LLVMConstInt(LLVMInt32TypeInContext(cg->ctx), (uint64_t)idx, 0);
        LLVMValueRef indices[2] = {idx0, idx1};
        return LLVMBuildGEP2(cg->b, se->llvm, base_ptr, indices, 2, "");
    }
    if (node->kind == VATR_NODE_UNARY && node->u.unary.op == VATR_TOK_STAR) {
        /* `*p` as an lvalue: the address is just the pointer value. */
        return gen_expr(cg, scope, node->u.unary.operand);
    }
    if (node->kind == VATR_NODE_INDEX) {
        const VatrNode *base = node->u.index.base;
        const VatrType *bt = (const VatrType *)base->resolved;
        LLVMValueRef idx = gen_expr(cg, scope, node->u.index.index);
        if (bt && bt->kind == VATR_TYPE_ARRAY) {
            LLVMTypeRef at = type_of(cg, bt);
            LLVMValueRef slot = gen_base_addr(cg, scope, base, at);
            LLVMValueRef idx0 = LLVMConstInt(LLVMInt32TypeInContext(cg->ctx), 0, 0);
            LLVMValueRef indices[2] = {idx0, idx};
            return LLVMBuildGEP2(cg->b, at, slot, indices, 2, "");
        }
        if (bt && bt->kind == VATR_TYPE_PTR) {
            LLVMTypeRef et = type_of(cg, bt->elem);
            LLVMValueRef base_val = gen_expr(cg, scope, base);
            LLVMValueRef indices[1] = {idx};
            return LLVMBuildGEP2(cg->b, et, base_val, indices, 1, "");
        }
        cg_error(cg, node, "codegen: index base is not array/pointer");
        return NULL;
    }
    return NULL;
}

static LLVMValueRef gen_expr(CG *cg, Scope *scope, const VatrNode *node) {
    if (!node) return LLVMConstNull(LLVMInt32TypeInContext(cg->ctx));
    switch (node->kind) {
    case VATR_NODE_INT_LIT: return gen_int_lit(cg, node);
    case VATR_NODE_CHAR_LIT: {
        const VatrType *t = (const VatrType *)node->resolved;
        LLVMTypeRef lt = type_of(cg, t);
        unsigned char code = node->u.char_lit.tok.str_value
                                 ? (unsigned char)node->u.char_lit.tok.str_value[0]
                                 : 0;
        return LLVMConstInt(lt, (uint64_t)code, 0);
    }
    case VATR_NODE_FLOAT_LIT: return gen_float_lit(cg, node);
    case VATR_NODE_BOOL_LIT:
        return LLVMConstInt(LLVMInt8TypeInContext(cg->ctx),
                            (uint64_t)node->u.bool_lit.value, 0);
    case VATR_NODE_STRING_LIT: {
        /* Emit the literal as a private rodata global and take its address with
         * a runtime (instruction) GEP. A runtime GEP keeps the reference
         * PC-relative, so the object links correctly with the default PIE
         * toolchain (a constant-folded GEP would emit an absolute R_X86_64_32S
         * relocation that PIE linking rejects). */
        const char *sval = node->u.string_lit.tok.str_value;
        size_t len = strlen(sval) + 1;
        LLVMTypeRef i8 = LLVMInt8TypeInContext(cg->ctx);
        LLVMTypeRef aty = VATR_ARRTYPE(i8, (unsigned)len);
        LLVMValueRef g = LLVMAddGlobal(cg->mod, aty, ".str");
        LLVMSetInitializer(
            g, LLVMConstStringInContext(cg->ctx, sval, (unsigned)len, 1));
        LLVMSetGlobalConstant(g, 1);
        LLVMSetLinkage(g, LLVMPrivateLinkage);
        LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(cg->ctx), 0, 0);
        LLVMValueRef idxs[2] = {zero, zero};
        return LLVMBuildInBoundsGEP2(cg->b, aty, g, idxs, 2, "");
    }
    case VATR_NODE_IDENT: return gen_ident(cg, scope, node);
    case VATR_NODE_BINARY: return gen_binary(cg, scope, node);
    case VATR_NODE_UNARY: return gen_unary(cg, scope, node);
    case VATR_NODE_CALL: return gen_call(cg, scope, node);
    case VATR_NODE_ENUM_CTOR: return gen_enum_ctor(cg, scope, node);
    case VATR_NODE_FIELD: {
        LLVMValueRef p = gen_lvalue(cg, scope, node);
        if (!p) return LLVMConstNull(type_of(cg, (const VatrType *)node->resolved));
        return LLVMBuildLoad2(cg->b, type_of(cg, (const VatrType *)node->resolved),
                              p, "");
    }
    case VATR_NODE_INDEX: {
        LLVMValueRef p = gen_lvalue(cg, scope, node);
        if (!p) return LLVMConstNull(type_of(cg, (const VatrType *)node->resolved));
        return LLVMBuildLoad2(cg->b, type_of(cg, (const VatrType *)node->resolved),
                              p, "");
    }
    case VATR_NODE_SPAWN:
        return gen_spawn(cg, scope, node);
    case VATR_NODE_SYNC:
        return gen_sync(cg, scope, node);
    default:
        cg_error(cg, node, "codegen: unsupported expression '%s'",
                 vatr_node_kind_name(node->kind));
        return LLVMConstNull(LLVMInt32TypeInContext(cg->ctx));
    }
}

/* ======================================================================= */
/* Statement generation                                                    */
/* ======================================================================= */

static int block_terminated(LLVMBasicBlockRef bb) {
    return LLVMGetBasicBlockTerminator(bb) != NULL;
}

static int current_block_terminated(CG *cg) {
    LLVMBasicBlockRef cur = LLVMGetInsertBlock(cg->b);
    return cur ? block_terminated(cur) : 1;
}

static void gen_stmt(CG *cg, Scope *scope, const VatrNode *node);

static void gen_block(CG *cg, Scope *parent, const VatrNode *block) {
    Scope child;
    memset(&child, 0, sizeof(child));
    child.parent = parent;
    for (size_t i = 0; i < block->u.block.stmts.count; i++) {
        gen_stmt(cg, &child, block->u.block.stmts.items[i]);
    }
}

static void gen_stmt(CG *cg, Scope *scope, const VatrNode *node) {
    switch (node->kind) {
    case VATR_NODE_LET: {
        const VatrType *t = (const VatrType *)node->resolved;
        LLVMTypeRef lt = type_of(cg, t);
        LLVMValueRef slot =
            LLVMBuildAlloca(cg->b, lt, tok_cstr(cg, &node->u.let.name));
        if (node->u.let.init) {
            LLVMValueRef iv = gen_expr(cg, scope, node->u.let.init);
            if (t->kind == VATR_TYPE_PTR &&
                node->u.let.init->kind == VATR_NODE_INT_LIT &&
                tok_to_u64(&node->u.let.init->u.int_lit.tok) == 0) {
                iv = LLVMConstNull(lt);
            } else {
                iv = cast_value(
                    cg, iv, (const VatrType *)node->u.let.init->resolved, t);
            }
            LLVMBuildStore(cg->b, iv, slot);
        }
        scope_declare(cg, scope, &node->u.let.name, slot);
        break;
    }
    case VATR_NODE_IF: {
        LLVMValueRef cond = as_cond(cg, gen_expr(cg, scope, node->u.if_stmt.cond));
        LLVMBasicBlockRef then_b =
            LLVMAppendBasicBlockInContext(cg->ctx, LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->b)), "then");
        LLVMBasicBlockRef else_b =
            LLVMAppendBasicBlockInContext(cg->ctx, LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->b)), "else");
        LLVMBasicBlockRef merge_b =
            LLVMAppendBasicBlockInContext(cg->ctx, LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->b)), "merge");
        LLVMBuildCondBr(cg->b, cond, then_b, else_b);
        LLVMPositionBuilderAtEnd(cg->b, then_b);
        gen_block(cg, scope, node->u.if_stmt.then_body);
        int then_term = current_block_terminated(cg);
        if (!then_term) LLVMBuildBr(cg->b, merge_b);
        LLVMPositionBuilderAtEnd(cg->b, else_b);
        if (node->u.if_stmt.else_body) {
            if (node->u.if_stmt.else_body->kind == VATR_NODE_BLOCK)
                gen_block(cg, scope, node->u.if_stmt.else_body);
            else
                gen_stmt(cg, scope, node->u.if_stmt.else_body);
        }
        int else_term = current_block_terminated(cg);
        if (!else_term) LLVMBuildBr(cg->b, merge_b);
        LLVMPositionBuilderAtEnd(cg->b, merge_b);
        if (then_term && else_term) {
            /* both arms return: merge is unreachable, give it a terminator */
            LLVMBuildUnreachable(cg->b);
        }
        break;
    }
    case VATR_NODE_WHILE: {
        LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->b));
        LLVMBasicBlockRef cond_b = LLVMAppendBasicBlockInContext(cg->ctx, fn, "while.cond");
        LLVMBasicBlockRef body_b = LLVMAppendBasicBlockInContext(cg->ctx, fn, "while.body");
        LLVMBasicBlockRef merge_b = LLVMAppendBasicBlockInContext(cg->ctx, fn, "while.end");
        LLVMBuildBr(cg->b, cond_b);
        LLVMPositionBuilderAtEnd(cg->b, cond_b);
        LLVMValueRef cond = as_cond(cg, gen_expr(cg, scope, node->u.while_stmt.cond));
        LLVMBuildCondBr(cg->b, cond, body_b, merge_b);
        LLVMPositionBuilderAtEnd(cg->b, body_b);
        /* Guard the fixed-size loop stack (64): beyond that we still compile
         * the loop body but break/continue inside won't be tracked (degrades to
         * a wrong jump, never an out-of-bounds write). */
        if (cg->loop_depth < 64) {
            cg->loop_break[cg->loop_depth] = merge_b;
            cg->loop_cont[cg->loop_depth] = cond_b;
            cg->loop_depth++;
        }
        gen_block(cg, scope, node->u.while_stmt.body);
        if (cg->loop_depth > 0) cg->loop_depth--;
        if (!current_block_terminated(cg)) LLVMBuildBr(cg->b, cond_b);
        LLVMPositionBuilderAtEnd(cg->b, merge_b);
        break;
    }
    case VATR_NODE_FOR: {
        if (node->u.for_stmt.init) {
            if (node->u.for_stmt.init->kind == VATR_NODE_LET)
                gen_stmt(cg, scope, node->u.for_stmt.init);
            else
                (void)gen_expr(cg, scope, node->u.for_stmt.init);
        }
        LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->b));
        LLVMBasicBlockRef cond_b = LLVMAppendBasicBlockInContext(cg->ctx, fn, "for.cond");
        LLVMBasicBlockRef body_b = LLVMAppendBasicBlockInContext(cg->ctx, fn, "for.body");
        LLVMBasicBlockRef step_b = LLVMAppendBasicBlockInContext(cg->ctx, fn, "for.step");
        LLVMBasicBlockRef merge_b = LLVMAppendBasicBlockInContext(cg->ctx, fn, "for.end");
        LLVMBuildBr(cg->b, cond_b);
        LLVMPositionBuilderAtEnd(cg->b, cond_b);
        if (node->u.for_stmt.cond) {
            LLVMValueRef cond = as_cond(cg, gen_expr(cg, scope, node->u.for_stmt.cond));
            LLVMBuildCondBr(cg->b, cond, body_b, merge_b);
        } else {
            LLVMBuildBr(cg->b, body_b);
        }
        LLVMPositionBuilderAtEnd(cg->b, body_b);
        if (cg->loop_depth < 64) {
            cg->loop_break[cg->loop_depth] = merge_b;
            cg->loop_cont[cg->loop_depth] = step_b;
            cg->loop_depth++;
        }
        gen_block(cg, scope, node->u.for_stmt.body);
        if (cg->loop_depth > 0) cg->loop_depth--;
        if (!current_block_terminated(cg)) LLVMBuildBr(cg->b, step_b);
        LLVMPositionBuilderAtEnd(cg->b, step_b);
        if (node->u.for_stmt.step) (void)gen_expr(cg, scope, node->u.for_stmt.step);
        LLVMBuildBr(cg->b, cond_b);
        LLVMPositionBuilderAtEnd(cg->b, merge_b);
        break;
    }
    case VATR_NODE_BREAK: {
        if (cg->loop_depth > 0) {
            LLVMBuildBr(cg->b, cg->loop_break[cg->loop_depth - 1]);
            /* start an unreachable block so subsequent stmts have a home */
            LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->b));
            LLVMPositionBuilderAtEnd(cg->b,
                LLVMAppendBasicBlockInContext(cg->ctx, fn, "after.brk"));
        }
        break;
    }
    case VATR_NODE_CONTINUE: {
        if (cg->loop_depth > 0) {
            LLVMBuildBr(cg->b, cg->loop_cont[cg->loop_depth - 1]);
            LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->b));
            LLVMPositionBuilderAtEnd(cg->b,
                LLVMAppendBasicBlockInContext(cg->ctx, fn, "after.cont"));
        }
        break;
    }
    case VATR_NODE_RETURN: {
        if (node->u.ret.value) {
            LLVMValueRef v = gen_expr(cg, scope, node->u.ret.value);
            /* Insert a widening/narrowing cast so a value whose resolved type
             * differs from the function return type (only possible via
             * --relax-types non-literal widening, or literal promotion) is
             * converted to the declared return type. */
            if (cg->cur_ret) {
                v = cast_value(cg, v,
                               (const VatrType *)node->u.ret.value->resolved,
                               cg->cur_ret);
            }
            LLVMBuildRet(cg->b, v);
        } else {
            LLVMBuildRetVoid(cg->b);
        }
        break;
    }
    case VATR_NODE_PARALLEL_FOR:
        gen_parallel_for(cg, scope, node);
        break;
    case VATR_NODE_MATCH:
        gen_match(cg, scope, node);
        break;
    case VATR_NODE_BLOCK:
        gen_block(cg, scope, node);
        break;
    case VATR_NODE_EXPR_STMT:
        (void)gen_expr(cg, scope, node->u.expr_stmt.expr);
        break;
    default:
        cg_error(cg, node, "codegen: unsupported statement '%s'",
                 vatr_node_kind_name(node->kind));
        break;
    }
}

/* ======================================================================= */
/* Function / intrinsic emission                                           */
/* ======================================================================= */

static void emit_default_return(CG *cg, const VatrType *ret) {
    if (ret && ret->kind == VATR_TYPE_VOID) {
        LLVMBuildRetVoid(cg->b);
    } else {
        LLVMBuildRet(cg->b, LLVMConstNull(type_of(cg, ret)));
    }
}

static void build_function(CG *cg, const VatrNode *fn, const VatrFuncSig *sig) {
    /* Bound the loop by the SMALLER of the node's own param count and the
     * resolved signature's param_count. We index BOTH fn->u.func.params.items[]
     * (for names) and sig->params[] (for types) in this loop, so np must stay
     * within both arrays. Normally they are equal (the typechecker now rejects
     * duplicate function names, so sig resolved by name IS this node's own
     * signature); the min() is defense-in-depth so a mismatch can never read
     * past either list. Do NOT derive the node-list bound from sig alone. */
    size_t np = fn->u.func.params.count;
    if (np > sig->param_count) np = sig->param_count;
    LLVMTypeRef *pt = (LLVMTypeRef *)vatr_arena_calloc(
        cg->scratch, np ? np : 1, sizeof(LLVMTypeRef));
    for (size_t i = 0; i < np; i++) pt[i] = type_of(cg, sig->params[i]);
    LLVMValueRef fnv =
        LLVMGetNamedFunction(cg->mod, tok_cstr(cg, &sig->name));
    if (!fnv) {
        LLVMTypeRef ft = LLVMFunctionType(type_of(cg, sig->ret_type), pt,
                                          (unsigned)np, 0);
        fnv = LLVMAddFunction(cg->mod, tok_cstr(cg, &sig->name), ft);
    }

    LLVMBasicBlockRef entry =
        LLVMAppendBasicBlockInContext(cg->ctx, fnv, "entry");
    LLVMPositionBuilderAtEnd(cg->b, entry);

    Scope top;
    memset(&top, 0, sizeof(top));
    for (size_t i = 0; i < np; i++) {
        LLVMValueRef pv = LLVMGetParam(fnv, (unsigned)i);
        LLVMValueRef slot = LLVMBuildAlloca(cg->b, type_of(cg, sig->params[i]),
                                            sig->params[i]->kind == VATR_TYPE_PTR
                                                ? "ptrparam"
                                                : "param");
        LLVMBuildStore(cg->b, pv, slot);
        scope_declare(cg, &top, &fn->u.func.params.items[i]->u.param.name,
                      slot);
    }
    cg->cur_ret = sig->ret_type;
    cg->cur_fn = fnv;
    gen_block(cg, &top, fn->u.func.body);
    if (!current_block_terminated(cg)) emit_default_return(cg, sig->ret_type);
}

static void emit_layout_intrinsics(CG *cg) {
    LLVMTypeRef i64 = LLVMInt64TypeInContext(cg->ctx);
    LLVMTargetDataRef td = LLVMGetModuleDataLayout(cg->mod);
    const VatrTypeResult *tr = &cg->hir->types;
    for (size_t s = 0; s < tr->struct_count; s++) {
        const VatrStructDef *def = tr->structs[s];
        StructEntry *se = get_struct_entry(cg, def);
        build_struct_body(cg, se);
        char name[512];

        /* size from the type checker's computed layout */
        snprintf(name, sizeof(name), "__vatr_sizeof_%.*s",
                 (int)def->name.length, def->name.start);
        LLVMTypeRef ft = LLVMFunctionType(i64, NULL, 0, 0);
        LLVMValueRef f = LLVMAddFunction(cg->mod, name, ft);
        LLVMBasicBlockRef bb =
            LLVMAppendBasicBlockInContext(cg->ctx, f, "entry");
        LLVMPositionBuilderAtEnd(cg->b, bb);
        LLVMBuildRet(cg->b, LLVMConstInt(i64, (uint64_t)def->size, 0));

        /* size as the LLVM type actually reports (store size) */
        snprintf(name, sizeof(name), "__vatr_llvm_sizeof_%.*s",
                 (int)def->name.length, def->name.start);
        LLVMValueRef lf = LLVMAddFunction(cg->mod, name, ft);
        LLVMBasicBlockRef lb =
            LLVMAppendBasicBlockInContext(cg->ctx, lf, "entry");
        LLVMPositionBuilderAtEnd(cg->b, lb);
        LLVMBuildRet(cg->b, LLVMConstInt(
            i64, (uint64_t)LLVMStoreSizeOfType(td, se->llvm), 0));

        /* per-field offsets (checker + LLVM) */
        for (size_t i = 0; i < def->field_count; i++) {
            const VatrFieldInfo *fi = &def->fields[i];
            snprintf(name, sizeof(name), "__vatr_offsetof_%.*s_%.*s",
                     (int)def->name.length, def->name.start,
                     (int)fi->name.length, fi->name.start);
            LLVMValueRef g = LLVMAddFunction(cg->mod, name, ft);
            LLVMBasicBlockRef gb =
                LLVMAppendBasicBlockInContext(cg->ctx, g, "entry");
            LLVMPositionBuilderAtEnd(cg->b, gb);
            LLVMBuildRet(cg->b, LLVMConstInt(i64, (uint64_t)fi->offset, 0));

            snprintf(name, sizeof(name), "__vatr_llvm_offsetof_%.*s_%.*s",
                     (int)def->name.length, def->name.start,
                     (int)fi->name.length, fi->name.start);
            LLVMValueRef lg = LLVMAddFunction(cg->mod, name, ft);
            LLVMBasicBlockRef lgb =
                LLVMAppendBasicBlockInContext(cg->ctx, lg, "entry");
            LLVMPositionBuilderAtEnd(cg->b, lgb);
            LLVMBuildRet(cg->b, LLVMConstInt(
                i64, (uint64_t)LLVMOffsetOfElement(
                    td, se->llvm, (unsigned)se->field_elem[i]), 0));
        }
    }
}

/* ======================================================================= */
/* Module construction                                                     */
/* ======================================================================= */

static void build_module(CG *cg) {
    const VatrTypeResult *tr = &cg->hir->types;

    /* pass 1: create all struct types (so type_of can resolve them) */
    for (size_t i = 0; i < tr->struct_count; i++) {
        (void)get_struct_entry(cg, tr->structs[i]);
    }
    /* pass 1b: create all enum types (tagged unions) */
    for (size_t i = 0; i < tr->enum_count; i++) {
        (void)get_enum_entry(cg, tr->enums[i]);
    }

    /* pass 2: function signatures (declarations first for forward refs) */
    for (size_t i = 0; i < tr->function_count; i++) {
        const VatrFuncSig *sig = &tr->functions[i];
        if (sig->is_kernel) continue; /* kernels: .cu skeleton, not lowered here */
        if (sig->is_builtin) continue; /* lowered to libc in gen_call */
        size_t np = sig->param_count;
        LLVMTypeRef *pt = (LLVMTypeRef *)vatr_arena_calloc(
            cg->scratch, np ? np : 1, sizeof(LLVMTypeRef));
        for (size_t j = 0; j < np; j++) pt[j] = type_of(cg, sig->params[j]);
        LLVMTypeRef ft = LLVMFunctionType(type_of(cg, sig->ret_type), pt,
                                          (unsigned)np, 0);
        LLVMAddFunction(cg->mod, tok_cstr(cg, &sig->name), ft);
    }

    /* pass 3: emit layout intrinsics */
    emit_layout_intrinsics(cg);

    /* pass 4: bodies */
    const VatrNodeList *items = &cg->hir->program->u.program.items;
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *n = items->items[i];
        if (n->kind != VATR_NODE_FUNC) continue;
        if (n->u.func.is_extern) continue; /* no body for extern declarations */
        const VatrFuncSig *sig = vatr_hir_func_sig(cg->hir, &n->u.func.name);
        if (!sig) continue;
        build_function(cg, n, sig);
    }
}

static int init_cg(CG *cg, const VatrHir *hir, VatrArena *scratch) {
    memset(cg, 0, sizeof(*cg));
    cg->hir = hir;
    cg->scratch = scratch;
    cg->ctx = LLVMContextCreate();
    if (!cg->ctx) return 0;
    cg->mod = LLVMModuleCreateWithNameInContext("vatric", cg->ctx);
    if (!cg->mod) return 0;
    cg->b = LLVMCreateBuilderInContext(cg->ctx);
    if (!cg->b) return 0;
    return 1;
}

char *vatr_codegen_to_ir_string(const VatrHir *hir, VatrError *err) {
    VatrArena *scratch = vatr_arena_create(0);
    CG cg;
    if (!init_cg(&cg, hir, scratch)) {
        vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0, "codegen init failed");
        vatr_arena_destroy(scratch);
        return NULL;
    }
    build_module(&cg);
    char *out = NULL;
    if (!cg.failed) {
        char *msg = NULL;
        if (LLVMVerifyModule(cg.mod, LLVMReturnStatusAction, &msg)) {
            vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0, "LLVM verify: %s",
                           msg ? msg : "unknown");
            LLVMDisposeMessage(msg);
        } else {
            out = LLVMPrintModuleToString(cg.mod);
        }
    } else {
        *err = cg.err;
    }
    LLVMDisposeBuilder(cg.b);
    LLVMDisposeModule(cg.mod);
    LLVMContextDispose(cg.ctx);
    vatr_arena_destroy(scratch);
    return out;
}

int vatr_codegen_to_object(const VatrHir *hir, const char *out_path,
                           VatrError *err) {
    VatrArena *scratch = vatr_arena_create(0);
    CG cg;
    if (!init_cg(&cg, hir, scratch)) {
        vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0, "codegen init failed");
        vatr_arena_destroy(scratch);
        return 1;
    }
    int rc = 1;

    /* Set up the target machine and data layout BEFORE building the module so
     * the layout intrinsics can report the true LLVM struct sizes/offsets. */
    LLVMInitializeAllTargetInfos();
    LLVMInitializeAllTargets();
    LLVMInitializeAllTargetMCs();
    LLVMInitializeAllAsmParsers();
    LLVMInitializeAllAsmPrinters();
    char *triple = LLVMGetDefaultTargetTriple();
    LLVMTargetRef tgt = NULL;
    char *tmsg = NULL;
    if (LLVMGetTargetFromTriple(triple, &tgt, &tmsg)) {
        vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0,
                       "target lookup failed: %s", tmsg ? tmsg : "?");
        LLVMDisposeMessage(tmsg);
        LLVMDisposeMessage(triple);
        goto done;
    }
    LLVMTargetMachineRef tm = LLVMCreateTargetMachine(
        tgt, triple, "generic", "", LLVMCodeGenLevelDefault,
        LLVMRelocPIC, LLVMCodeModelSmall);
    LLVMSetTarget(cg.mod, triple);
    LLVMTargetDataRef td0 = LLVMCreateTargetDataLayout(tm);
    char *dlstr = LLVMCopyStringRepOfTargetData(td0);
    LLVMSetDataLayout(cg.mod, dlstr);
    LLVMDisposeMessage(dlstr);
    LLVMDisposeTargetData(td0);
    LLVMDisposeMessage(triple);

    build_module(&cg);
    if (cg.failed) {
        *err = cg.err;
        LLVMDisposeTargetMachine(tm);
        goto done;
    }
    {
        char *msg = NULL;
        if (LLVMVerifyModule(cg.mod, LLVMReturnStatusAction, &msg)) {
            vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0, "LLVM verify: %s",
                           msg ? msg : "unknown");
            LLVMDisposeMessage(msg);
            LLVMDisposeTargetMachine(tm);
            goto done;
        }
    }
    {
        char *emsg = NULL;
        if (LLVMTargetMachineEmitToFile(tm, cg.mod, (char *)out_path,
                                        LLVMObjectFile, &emsg)) {
            vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0, "emit failed: %s",
                           emsg ? emsg : "?");
            LLVMDisposeMessage(emsg);
            LLVMDisposeTargetMachine(tm);
            goto done;
        }
        LLVMDisposeTargetMachine(tm);
    }
    rc = 0;
done:
    LLVMDisposeBuilder(cg.b);
    LLVMDisposeModule(cg.mod);
    LLVMContextDispose(cg.ctx);
    vatr_arena_destroy(scratch);
    return rc;
}
