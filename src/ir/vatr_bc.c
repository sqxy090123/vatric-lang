#include "vatr_bc.h"
#include "vatr_token.h"
#include "vatr_type.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int vatr_native_lookup(const char *name, size_t len) {
    struct { const char *n; int id; } tbl[] = {
        {"__vatr_print", VATR_NATIVE_PRINT},
        {"puts", VATR_NATIVE_PUTS},
        {"malloc", VATR_NATIVE_MALLOC},
        {"free", VATR_NATIVE_FREE},
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); i++) {
        size_t l = strlen(tbl[i].n);
        if (l == len && memcmp(name, tbl[i].n, len) == 0) return tbl[i].id;
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Growable byte buffer                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    uint8_t *b;
    size_t len;
    size_t cap;
    int oom;
} Buf;static void buf_init(Buf *x) { x->b = NULL; x->len = x->cap = 0; x->oom = 0; }

static void buf_reserve(Buf *x, size_t extra) {
    if (x->oom) return;
    if (x->len + extra > x->cap) {
        size_t nc = x->cap ? x->cap * 2 : 64;
        while (nc < x->len + extra) nc *= 2;
        uint8_t *nb = (uint8_t *)realloc(x->b, nc);
        if (!nb) { x->oom = 1; return; }
        x->b = nb;
        x->cap = nc;
    }
}

static void buf_u8(Buf *x, uint8_t v) {
    buf_reserve(x, 1);
    if (x->oom) return;
    x->b[x->len++] = v;
}

/* Little-endian 16-bit operand (LOAD/STORE/ADDR slot). */
static void buf_le16(Buf *x, uint16_t v) {
    buf_reserve(x, 2);
    if (x->oom) return;
    x->b[x->len++] = (uint8_t)(v & 0xFF);
    x->b[x->len++] = (uint8_t)((v >> 8) & 0xFF);
}

static void buf_le32(Buf *x, uint32_t v) {
    buf_reserve(x, 4);
    if (x->oom) return;
    x->b[x->len++] = (uint8_t)(v & 0xFF);
    x->b[x->len++] = (uint8_t)((v >> 8) & 0xFF);
    x->b[x->len++] = (uint8_t)((v >> 16) & 0xFF);
    x->b[x->len++] = (uint8_t)((v >> 24) & 0xFF);
}

static void buf_le64(Buf *x, uint64_t v) {
    for (int i = 0; i < 8; i++) buf_u8(x, (uint8_t)((v >> (8 * i)) & 0xFF));
}

static void buf_bytes(Buf *x, const uint8_t *p, size_t n) {
    buf_reserve(x, n);
    if (x->oom) return;
    memcpy(x->b + x->len, p, n);
    x->len += n;
}

/* Patch a 4-byte little-endian signed offset at absolute position pos. */
static void buf_patch_s32(Buf *x, size_t pos, int32_t v) {
    if (pos + 4 > x->len) return;
    x->b[pos] = (uint8_t)(v & 0xFF);
    x->b[pos + 1] = (uint8_t)((v >> 8) & 0xFF);
    x->b[pos + 2] = (uint8_t)((v >> 16) & 0xFF);
    x->b[pos + 3] = (uint8_t)((v >> 24) & 0xFF);
}

/* Record `pos` (the placeholder offset of a JMP emitted by break/continue) in
 * the innermost loop's break/continue site list so it can be patched to the
 * loop's target once the loop body is fully emitted. Offsets are relative to
 * the code buffer, computed entirely at compile time. */
static void push_site(size_t **sites, size_t *n, size_t *cap, size_t pos) {
    if (*n == *cap) {
        size_t nc = *cap ? *cap * 2 : 8;
        size_t *ns = (size_t *)realloc(*sites, nc * sizeof(size_t));
        if (!ns) return;
        *sites = ns;
        *cap = nc;
    }
    (*sites)[(*n)++] = pos;
}

/* ------------------------------------------------------------------ */
/* Local scope tracking                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *name; /* points into source buffer */
    size_t name_len;
    uint16_t slot;
} Binding;

typedef struct {
    Binding *binds;
    size_t count, cap;
} Scope;

typedef struct {
    VatrBcModule *m;
    const VatrHir *hir;
    VatrError *err;
    int failed;
    /* current function state */
    uint8_t n_params;
    uint8_t ret_type;
    uint8_t *param_types;
    uint16_t n_locals;
    Scope *scopes;
    size_t scope_count, scope_cap;
    /* break/continue jump-site lists for the innermost enclosing loop. Each
     * entry records the position of a placeholder offset that must be patched
     * to the loop's break/continue target once the loop is fully emitted. */
    size_t *brk_sites, *cont_sites;
    size_t brk_n, brk_cap, cont_n, cont_cap;
    int loop_depth;
    /* function names in program order, parallel to m->funcs */
    VatrToken *fnames;
    size_t fn_cap;
} VbcCtx;

static void scope_push(VbcCtx *c) {
    if (c->scope_count == c->scope_cap) {
        size_t nc = c->scope_cap ? c->scope_cap * 2 : 4;
        Scope *ns = (Scope *)realloc(c->scopes, nc * sizeof(Scope));
        if (!ns) { c->failed = 1; return; }
        c->scopes = ns;
        c->scope_cap = nc;
    }
    Scope *s = &c->scopes[c->scope_count++];
    s->binds = NULL;
    s->count = s->cap = 0;
}

static void scope_pop(VbcCtx *c) {
    if (c->scope_count > 0) {
        Scope *s = &c->scopes[c->scope_count - 1];
        free(s->binds);
        c->scope_count--;
    }
}

static int scope_bind(VbcCtx *c, const VatrToken *name, uint16_t slot) {
    Scope *s = &c->scopes[c->scope_count - 1];
    if (s->count == s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 4;
        Binding *nb = (Binding *)realloc(s->binds, nc * sizeof(Binding));
        if (!nb) { c->failed = 1; return -1; }
        s->binds = nb;
        s->cap = nc;
    }
    Binding *b = &s->binds[s->count++];
    b->name = name->start;
    b->name_len = name->length;
    b->slot = slot;
    return 0;
}

/* Look up a variable slot by name; -1 if not in scope. */
static int scope_lookup(const VbcCtx *c, const VatrToken *name) {
    for (size_t i = c->scope_count; i > 0; i--) {
        const Scope *s = &c->scopes[i - 1];
        for (size_t j = s->count; j > 0; j--) {
            const Binding *b = &s->binds[j - 1];
            if (b->name_len == name->length &&
                memcmp(b->name, name->start, name->length) == 0)
                return b->slot;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static void fail(VbcCtx *c, const VatrNode *n, const char *msg) {
    if (!c->failed) {
        vatr_error_set(c->err, VATR_ERR_CODEGEN, n ? n->line : 0,
                       n ? n->col : 0, "%s", msg);
        c->failed = 1;
    }
}

static VbcType vbc_type_of(const VatrType *t, const VatrNode *n,
                           VbcCtx *c) {
    if (!t) {
        fail(c, n, "VM backend: missing resolved type");
        return VBC_T_VOID;
    }
    switch (t->kind) {
    case VATR_TYPE_VOID: return VBC_T_VOID;
    case VATR_TYPE_BOOL:
    case VATR_TYPE_I8:
    case VATR_TYPE_I16:
    case VATR_TYPE_I32:
    case VATR_TYPE_I64:
    case VATR_TYPE_ISIZE: return VBC_T_I64;
    case VATR_TYPE_U8:
    case VATR_TYPE_U16:
    case VATR_TYPE_U32:
    case VATR_TYPE_U64:
    case VATR_TYPE_USIZE:
    case VATR_TYPE_PTR:
    case VATR_TYPE_ENUM: return VBC_T_U64;
    case VATR_TYPE_F32:
    case VATR_TYPE_F64: return VBC_T_F64;
    default:
        fail(c, n, "VM backend not supported yet (pointer/struct/array type)");
        return VBC_T_VOID;
    }
}

static int is_unsigned_kind(VatrTypeKind k) {
    return k == VATR_TYPE_U8 || k == VATR_TYPE_U16 || k == VATR_TYPE_U32 ||
           k == VATR_TYPE_U64 || k == VATR_TYPE_USIZE;
}

static int is_float_kind(VatrTypeKind k) {
    return k == VATR_TYPE_F32 || k == VATR_TYPE_F64;
}

/* Parse an integer literal lexeme into a signed/unsigned 64-bit value. */
static int64_t parse_i64(const VatrToken *t) {
    char tmp[64];
    size_t n = t->length < sizeof(tmp) - 1 ? t->length : sizeof(tmp) - 1;
    memcpy(tmp, t->start, n);
    tmp[n] = '\0';
    return (int64_t)strtoll(tmp, NULL, 0);
}

static uint64_t parse_u64(const VatrToken *t) {
    char tmp[64];
    size_t n = t->length < sizeof(tmp) - 1 ? t->length : sizeof(tmp) - 1;
    memcpy(tmp, t->start, n);
    tmp[n] = '\0';
    return (uint64_t)strtoull(tmp, NULL, 0);
}

/* Intern a string into the module's string blob; returns its byte offset. */
static uint64_t bc_intern_str(VbcCtx *c, const char *s, size_t len) {
    VatrBcModule *m = c->m;
    if (m->str_len + len + 1 > m->cap_str) {
        size_t nc = m->cap_str ? m->cap_str * 2 : 64;
        while (nc < m->str_len + len + 1) nc *= 2;
        uint8_t *nb = (uint8_t *)vatr_arena_alloc(m->arena, nc);
        if (!nb) { c->failed = 1; return 0; }
        if (m->str_blob) memcpy(nb, m->str_blob, m->str_len);
        m->str_blob = nb;
        m->cap_str = nc;
    }
    uint64_t off = m->str_len;
    memcpy(m->str_blob + m->str_len, s, len);
    m->str_len += len;
    m->str_blob[m->str_len++] = '\0';
    return off;
}

static uint32_t bc_add_const(VbcCtx *c, uint8_t tag, uint64_t bits) {
    VatrBcModule *m = c->m;
    if (m->n_consts == m->cap_consts) {
        size_t nc = m->cap_consts ? m->cap_consts * 2 : 16;
        VatrBcConst *nb = (VatrBcConst *)vatr_arena_alloc(
            m->arena, nc * sizeof(VatrBcConst));
        if (!nb) { c->failed = 1; return 0; }
        if (m->consts) memcpy(nb, m->consts, m->n_consts * sizeof(VatrBcConst));
        m->consts = nb;
        m->cap_consts = nc;
    }
    VatrBcConst *k = &m->consts[m->n_consts++];
    k->tag = tag;
    k->bits = bits;
    return (uint32_t)(m->n_consts - 1);
}

/* Resolve a callee identifier to a function index in the module. */
static int bc_func_index(VbcCtx *c, const VatrToken *name) {
    for (size_t i = 0; i < c->m->n_funcs; i++) {
        if (c->fnames[i].length == name->length &&
            memcmp(c->fnames[i].start, name->start, name->length) == 0)
            return (int)i;
    }
    return -1;
}

/* Find the variant info of `vn` within `edef`, or NULL. */
static const VatrEnumVariantInfo *bc_enum_variant(VbcCtx *c,
                                                  const VatrEnumDef *edef,
                                                  const VatrToken *vn) {
    (void)c;
    for (size_t i = 0; i < edef->variant_count; i++) {
        if (edef->variants[i].name.length == vn->length &&
            memcmp(edef->variants[i].name.start, vn->start, vn->length) == 0)
            return &edef->variants[i];
    }
    return NULL;
}

/* Look up the enum def for an enum-typed resolved type, or NULL. */
static const VatrEnumDef *bc_enum_def_of(const VatrType *t) {
    if (!t || t->kind != VATR_TYPE_ENUM) return NULL;
    return t->enum_def;
}

/* ------------------------------------------------------------------ */
/* Expression emission                                                 */
/* ------------------------------------------------------------------ */

static void emit_expr(VbcCtx *c, Buf *code, const VatrNode *e);

/* Emit an operand-free opcode. */
static void op(Buf *code, uint8_t opcode) { buf_u8(code, opcode); }

static void emit_expr(VbcCtx *c, Buf *code, const VatrNode *e) {
    if (c->failed || !e) return;
    switch (e->kind) {
    case VATR_NODE_INT_LIT: {
        const VatrType *t = (const VatrType *)e->resolved;
        if (t && is_unsigned_kind(t->kind)) {
            op(code, VBC_OP_PUSH_U64);
            buf_le64(code, parse_u64(&e->u.int_lit.tok));
        } else {
            op(code, VBC_OP_PUSH_I64);
            buf_le64(code, (uint64_t)parse_i64(&e->u.int_lit.tok));
        }
        break;
    }
    case VATR_NODE_FLOAT_LIT: {
        char tmp[64];
        size_t n = e->u.float_lit.tok.length < sizeof(tmp) - 1
                       ? e->u.float_lit.tok.length
                       : sizeof(tmp) - 1;
        memcpy(tmp, e->u.float_lit.tok.start, n);
        tmp[n] = '\0';
        op(code, VBC_OP_PUSH_F64);
        double v = strtod(tmp, NULL);
        union { double d; uint64_t u; } u;
        u.d = v;
        buf_le64(code, u.u);
        break;
    }
    case VATR_NODE_STRING_LIT: {
        uint64_t off = bc_intern_str(c, e->u.string_lit.tok.str_value,
                                     e->u.string_lit.tok.str_length);
        uint32_t ci = bc_add_const(c, VBC_T_STR, off);
        op(code, VBC_OP_PUSH_STR);
        buf_le32(code, ci);
        break;
    }
    case VATR_NODE_BOOL_LIT: {
        op(code, VBC_OP_PUSH_I64);
        buf_le64(code, e->u.bool_lit.value ? 1 : 0);
        break;
    }
    case VATR_NODE_IDENT: {
        int slot = scope_lookup(c, &e->u.ident.name);
        if (slot < 0) {
            fail(c, e, "VM backend: unknown local variable");
            return;
        }
        op(code, VBC_OP_LOAD);
        buf_le16(code, (uint16_t)slot);
        break;
    }
    case VATR_NODE_BINARY: {
        const VatrNode *bin = e;
        if (bin->u.binary.op == VATR_TOK_ASSIGN) {
            const VatrNode *lhs = bin->u.binary.lhs;
            if (lhs->kind == VATR_NODE_IDENT) {
                /* x = expr  =>  <expr> DUP STORE x   (value remains on stack) */
                emit_expr(c, code, bin->u.binary.rhs);
                op(code, VBC_OP_DUP);
                int slot = scope_lookup(c, &lhs->u.ident.name);
                if (slot < 0) { fail(c, e, "VM backend: assignment to unknown var"); return; }
                op(code, VBC_OP_STORE);
                buf_le16(code, (uint16_t)slot);
                return;
            }
            /* `*p = v` or `x[i] = v` (pointer lvalue): store through a pointer. */
            uint8_t sz = 0;
            if (lhs->kind == VATR_NODE_UNARY && lhs->u.unary.op == VATR_TOK_STAR) {
                const VatrType *lt = (const VatrType *)lhs->resolved;
                sz = (uint8_t)(lt ? lt->size : 8);
                emit_expr(c, code, lhs->u.unary.operand); /* push pointer */
            } else if (lhs->kind == VATR_NODE_INDEX) {
                const VatrNode *base = lhs->u.index.base;
                const VatrType *bt = (const VatrType *)base->resolved;
                if (!bt || bt->kind != VATR_TYPE_PTR || !bt->elem) {
                    fail(c, e, "VM backend: indexed store only on pointer");
                    return;
                }
                sz = (uint8_t)bt->elem->size;
                emit_expr(c, code, base);
                emit_expr(c, code, lhs->u.index.index);
                op(code, VBC_OP_PUSH_I64);
                buf_le64(code, sz);
                op(code, VBC_OP_MUL);
                op(code, VBC_OP_ADD); /* pointer + i*elem_size */
            } else {
                fail(c, e, "VM backend: assignment to unsupported lvalue");
                return;
            }
            if (sz != 1 && sz != 2 && sz != 4 && sz != 8) {
                fail(c, e, "VM backend: store size not supported");
                return;
            }
            emit_expr(c, code, bin->u.binary.rhs);
            op(code, VBC_OP_STOREF);
            buf_u8(code, sz);
            return;
        }
        emit_expr(c, code, bin->u.binary.lhs);
        emit_expr(c, code, bin->u.binary.rhs);
        const VatrType *lt = (const VatrType *)bin->u.binary.lhs->resolved;
        VatrTypeKind k = lt ? lt->kind : VATR_TYPE_INVALID;
        uint8_t o = 0;
        if (is_float_kind(k)) {
            switch (bin->u.binary.op) {
            case VATR_TOK_PLUS: o = VBC_OP_FADD; break;
            case VATR_TOK_MINUS: o = VBC_OP_FSUB; break;
            case VATR_TOK_STAR: o = VBC_OP_FMUL; break;
            case VATR_TOK_SLASH: o = VBC_OP_FDIV; break;
            case VATR_TOK_EQEQ: o = VBC_OP_EQ; break;
            case VATR_TOK_NEQ: o = VBC_OP_NE; break;
            case VATR_TOK_LT: o = VBC_OP_FLT; break;
            case VATR_TOK_LE: o = VBC_OP_FLE; break;
            case VATR_TOK_GT: o = VBC_OP_FGT; break;
            case VATR_TOK_GE: o = VBC_OP_FGE; break;
            default: o = 0; break;
            }
        } else if (is_unsigned_kind(k)) {
            switch (bin->u.binary.op) {
            case VATR_TOK_PLUS: o = VBC_OP_ADD; break;
            case VATR_TOK_MINUS: o = VBC_OP_SUB; break;
            case VATR_TOK_STAR: o = VBC_OP_MUL; break;
            case VATR_TOK_SLASH: o = VBC_OP_UDIV; break;
            case VATR_TOK_PERCENT: o = VBC_OP_UMOD; break;
            case VATR_TOK_EQEQ: o = VBC_OP_EQ; break;
            case VATR_TOK_NEQ: o = VBC_OP_NE; break;
            case VATR_TOK_LT: o = VBC_OP_ULT; break;
            case VATR_TOK_LE: o = VBC_OP_ULE; break;
            case VATR_TOK_GT: o = VBC_OP_UGT; break;
            case VATR_TOK_GE: o = VBC_OP_UGE; break;
            default: o = 0; break;
            }
        } else {
            switch (bin->u.binary.op) {
            case VATR_TOK_PLUS: o = VBC_OP_ADD; break;
            case VATR_TOK_MINUS: o = VBC_OP_SUB; break;
            case VATR_TOK_STAR: o = VBC_OP_MUL; break;
            case VATR_TOK_SLASH: o = VBC_OP_IDIV; break;
            case VATR_TOK_PERCENT: o = VBC_OP_IMOD; break;
            case VATR_TOK_EQEQ: o = VBC_OP_EQ; break;
            case VATR_TOK_NEQ: o = VBC_OP_NE; break;
            case VATR_TOK_LT: o = VBC_OP_ILT; break;
            case VATR_TOK_LE: o = VBC_OP_ILE; break;
            case VATR_TOK_GT: o = VBC_OP_IGT; break;
            case VATR_TOK_GE: o = VBC_OP_IGE; break;
            default: o = 0; break;
            }
        }
        /* Bitwise/shift operators apply to integer kinds (signed or unsigned).
         * The VM runtime already implements all of them
         * (BITAND/IOR/IXOR/SHL/SHR), so the codegen just needs to map the token. */
        if (o == 0 && !is_float_kind(k)) {
            switch (bin->u.binary.op) {
            case VATR_TOK_AMP:   o = VBC_OP_BITAND; break;
            case VATR_TOK_PIPE:  o = VBC_OP_IOR;    break;
            case VATR_TOK_CARET: o = VBC_OP_IXOR;   break;
            case VATR_TOK_SHL:   o = VBC_OP_SHL;    break;
            case VATR_TOK_SHR:
                /* logical shift for unsigned kinds, arithmetic for signed,
                 * matching the C/native backends (and the self-hosted VM
                 * codegen, which already picks USHR by type). */
                o = is_unsigned_kind(k) ? VBC_OP_USHR : VBC_OP_SHR;
                break;
            default: break;
            }
        }
        if (o == 0) {
            fail(c, e, "VM backend not supported yet (bitwise/other operator)");
            return;
        }
        op(code, o);
        break;
    }
    case VATR_NODE_UNARY: {
        if (e->u.unary.op == VATR_TOK_AMP) {
            /* `&x`: address of an assignable local (slot) or a dereference. */
            const VatrNode *opd = e->u.unary.operand;
            if (opd->kind == VATR_NODE_IDENT) {
                int slot = scope_lookup(c, &opd->u.ident.name);
                if (slot < 0) { fail(c, e, "VM backend: address-of unknown var"); return; }
                op(code, VBC_OP_ADDR);
                buf_le16(code, (uint16_t)slot);
            } else if (opd->kind == VATR_NODE_UNARY &&
                       opd->u.unary.op == VATR_TOK_STAR) {
                /* `&(*p)` == p */
                emit_expr(c, code, opd->u.unary.operand);
            } else {
                fail(c, e, "VM backend: address-of not supported for this operand");
            }
            break;
        }
        emit_expr(c, code, e->u.unary.operand);
        if (e->u.unary.op == VATR_TOK_MINUS) {
            op(code, VBC_OP_PUSH_I64);
            buf_le64(code, 0);
            op(code, VBC_OP_SUB);
        } else if (e->u.unary.op == VATR_TOK_PLUS) {
            /* no-op */
        } else if (e->u.unary.op == VATR_TOK_BANG) {
            /* !x  =>  (x == 0) */
            op(code, VBC_OP_PUSH_I64);
            buf_le64(code, 0);
            op(code, VBC_OP_EQ);
        } else if (e->u.unary.op == VATR_TOK_STAR) {
            /* `*p`: load `size` bytes through the pointer */
            const VatrType *pt = (const VatrType *)e->resolved;
            size_t sz = pt ? pt->size : 8;
            if (sz != 1 && sz != 2 && sz != 4 && sz != 8) {
                fail(c, e, "VM backend: dereference size not supported");
                return;
            }
            op(code, VBC_OP_DEREF);
            buf_u8(code, (uint8_t)sz);
        } else if (e->u.unary.op == VATR_TOK_TILDE) {
            /* ~x  =>  bitwise not */
            op(code, VBC_OP_BITNOT);
        } else {
            fail(c, e, "VM backend not supported yet (unary operator)");
        }
        break;
    }
    case VATR_NODE_CALL: {
        /* callee must be an identifier naming a function */
        const VatrNode *callee = e->u.call.callee;
        if (!callee || callee->kind != VATR_NODE_IDENT) {
            fail(c, e, "VM backend: indirect call not supported yet");
            return;
        }
        for (size_t i = 0; i < e->u.call.args.count; i++)
            emit_expr(c, code, e->u.call.args.items[i]);
        const VatrFuncSig *sig =
            vatr_hir_func_sig(c->hir, &callee->u.ident.name);
        if (!sig) {
            fail(c, e, "VM backend: unknown function");
            return;
        }
        /* Extern declarations and compiler builtins are dispatched through the
         * native registry (C functions). The VM only supports the registered
         * builtins (see vatr_native_lookup). */
        if (sig->is_extern || sig->is_builtin) {
            int nid = vatr_native_lookup(callee->u.ident.name.start,
                                         callee->u.ident.name.length);
            if (nid < 0) {
                fail(c, e, "VM backend: extern function not supported (only "
                           "puts/malloc/free/__vatr_print are registered)");
                return;
            }
            op(code, VBC_OP_CALL_NATIVE);
            buf_u8(code, (uint8_t)(nid & 0xFF));
            buf_u8(code, (uint8_t)((nid >> 8) & 0xFF));
            buf_u8(code, (uint8_t)e->u.call.args.count);
            buf_u8(code, vbc_type_of(sig->ret_type, e, c));
            break;
        }
        int idx = bc_func_index(c, &callee->u.ident.name);
        if (idx < 0) {
            fail(c, e, "VM backend: could not resolve function index");
            return;
        }
        op(code, VBC_OP_CALL);
        buf_le32(code, (uint32_t)idx);
        break;
    }
    case VATR_NODE_INDEX: {
        const VatrNode *base = e->u.index.base;
        const VatrType *bt = (const VatrType *)base->resolved;
        if (!bt || bt->kind != VATR_TYPE_PTR || !bt->elem) {
            fail(c, e, "VM backend not supported yet (index on non-pointer)");
            return;
        }
        uint8_t sz = (uint8_t)bt->elem->size;
        if (sz != 1 && sz != 2 && sz != 4 && sz != 8) {
            fail(c, e, "VM backend: index element size not supported");
            return;
        }
        emit_expr(c, code, base);
        emit_expr(c, code, e->u.index.index);
        op(code, VBC_OP_PUSH_I64);
        buf_le64(code, sz);
        op(code, VBC_OP_MUL);
        op(code, VBC_OP_ADD); /* pointer + i*elem_size */
        op(code, VBC_OP_DEREF);
        buf_u8(code, sz);
        break;
    }
    case VATR_NODE_ENUM_CTOR: {
        const VatrType *et = (const VatrType *)e->resolved;
        const VatrEnumDef *edef = bc_enum_def_of(et);
        const VatrEnumVariantInfo *vi = edef
            ? bc_enum_variant(c, edef, &e->u.enum_ctor.variant_name) : NULL;
        if (!edef || !vi) {
            fail(c, e, "VM backend: unknown enum constructor");
            return;
        }
        /* push payload args in order (arg0 deepest, arg{n-1} on top) */
        for (size_t i = 0; i < e->u.enum_ctor.args.count; i++)
            emit_expr(c, code, e->u.enum_ctor.args.items[i]);
        if (edef->size > 255 || edef->union_offset > 255) {
            fail(c, e, "VM backend: enum too large for the VM (max 255 bytes)");
            return;
        }
        op(code, VBC_OP_NEW_ENUM);
        uint64_t tag = (uint64_t)(vi - edef->variants);
        buf_u8(code, (uint8_t)(tag & 0xFF));
        buf_u8(code, (uint8_t)((tag >> 8) & 0xFF));
        buf_u8(code, (uint8_t)edef->union_offset);
        buf_u8(code, (uint8_t)edef->size);
        buf_u8(code, (uint8_t)vi->payload_count);
        for (size_t j = 0; j < vi->payload_count; j++) {
            buf_u8(code, (uint8_t)vi->payload_offsets[j]);
            buf_u8(code, (uint8_t)(vi->payloads[j] ? vi->payloads[j]->size : 8));
        }
        break;
    }
    case VATR_NODE_FIELD:
    case VATR_NODE_SPAWN:
    case VATR_NODE_SYNC:
        fail(c, e, "VM backend not supported yet (pointer/struct/parallel)");
        break;
    default:
        fail(c, e, "VM backend not supported yet (expression)");
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Statement emission                                                  */
/* ------------------------------------------------------------------ */

static void emit_stmt(VbcCtx *c, Buf *code, const VatrNode *s);

static void emit_block(VbcCtx *c, Buf *code, const VatrNode *block) {
    scope_push(c);
    if (block && block->kind == VATR_NODE_BLOCK) {
        for (size_t i = 0; i < block->u.block.stmts.count; i++)
            emit_stmt(c, code, block->u.block.stmts.items[i]);
    }
    scope_pop(c);
}

static void emit_stmt(VbcCtx *c, Buf *code, const VatrNode *s) {
    if (c->failed || !s) return;
    switch (s->kind) {
    case VATR_NODE_BLOCK:
        emit_block(c, code, s);
        break;

    case VATR_NODE_LET: {
        /* allocate the next local slot for this variable */
        uint16_t slot = c->n_locals++;
        if (slot >= 65535) { fail(c, s, "VM backend: too many locals"); return; }
        scope_bind(c, &s->u.let.name, slot);
        if (s->u.let.init) emit_expr(c, code, s->u.let.init);
        op(code, VBC_OP_STORE);
        buf_le16(code, (uint16_t)slot);
        break;
    }

    case VATR_NODE_IF: {
        emit_expr(c, code, s->u.if_stmt.cond);
        size_t jz_at = code->len;
        op(code, VBC_OP_JZ);
        buf_le32(code, 0); /* placeholder */
        emit_block(c, code, s->u.if_stmt.then_body);
        if (s->u.if_stmt.else_body) {
            size_t jmp_at = code->len;
            op(code, VBC_OP_JMP);
            buf_le32(code, 0); /* placeholder */
            size_t end = code->len;
            buf_patch_s32(code, jz_at + 1, (int32_t)(end - (jz_at + 4)));
            emit_block(c, code, s->u.if_stmt.else_body);
            buf_patch_s32(code, jmp_at + 1, (int32_t)(code->len - (jmp_at + 4)));
        } else {
            buf_patch_s32(code, jz_at + 1, (int32_t)(code->len - (jz_at + 4)));
        }
        break;
    }

    case VATR_NODE_WHILE: {
        size_t top = code->len;
        emit_expr(c, code, s->u.while_stmt.cond);
        size_t jz_at = code->len;
        op(code, VBC_OP_JZ);
        buf_le32(code, 0);
        /* continue targets the loop condition (top); break targets end. */
        size_t saved_brk_n = c->brk_n, saved_cont_n = c->cont_n;
        c->loop_depth++;
        emit_block(c, code, s->u.while_stmt.body);
        c->loop_depth--;
        size_t jmp_at = code->len;
        op(code, VBC_OP_JMP);
        buf_le32(code, (int32_t)(top - (jmp_at + 4)));
        buf_patch_s32(code, jz_at + 1, (int32_t)(code->len - (jz_at + 4)));
        /* Patch break sites to jump here (end of loop), continue to top. */
        for (size_t i = saved_brk_n; i < c->brk_n; i++)
            buf_patch_s32(code, c->brk_sites[i],
                          (int32_t)(code->len - (c->brk_sites[i] + 3)));
        for (size_t i = saved_cont_n; i < c->cont_n; i++)
            buf_patch_s32(code, c->cont_sites[i],
                          (int32_t)(top - (c->cont_sites[i] + 3)));
        c->brk_n = saved_brk_n;
        c->cont_n = saved_cont_n;
        break;
    }

    case VATR_NODE_FOR: {
        /* for (init; cond; step) body  =>  init; top: cond JZ end; body;
         * step; JMP top; end: */
        scope_push(c);
        if (s->u.for_stmt.init) {
            if (s->u.for_stmt.init->kind == VATR_NODE_LET) {
                uint16_t slot = c->n_locals++;
                if (slot >= 65535) { fail(c, s, "VM backend: too many locals"); }
                scope_bind(c, &s->u.for_stmt.init->u.let.name, slot);
                if (s->u.for_stmt.init->u.let.init)
                    emit_expr(c, code, s->u.for_stmt.init->u.let.init);
                op(code, VBC_OP_STORE);
                buf_le16(code, (uint16_t)slot);
            } else {
                emit_expr(c, code, s->u.for_stmt.init);
                op(code, VBC_OP_POP);
            }
        }
        size_t top = code->len;
        size_t saved_brk_n = c->brk_n, saved_cont_n = c->cont_n;
        size_t cont_target = top; /* no step => continue re-evaluates cond */
        c->loop_depth++;
        if (s->u.for_stmt.cond) {
            emit_expr(c, code, s->u.for_stmt.cond);
            size_t jz_at = code->len;
            op(code, VBC_OP_JZ);
            buf_le32(code, 0);
            emit_block(c, code, s->u.for_stmt.body);
            cont_target = code->len; /* continue runs the step */
            if (s->u.for_stmt.step) {
                emit_expr(c, code, s->u.for_stmt.step);
                op(code, VBC_OP_POP);
            }
            size_t jmp_at = code->len;
            op(code, VBC_OP_JMP);
            buf_le32(code, (int32_t)(top - (jmp_at + 4)));
            buf_patch_s32(code, jz_at + 1, (int32_t)(code->len - (jz_at + 4)));
        } else {
            emit_block(c, code, s->u.for_stmt.body);
            cont_target = code->len; /* continue runs the step */
            if (s->u.for_stmt.step) {
                emit_expr(c, code, s->u.for_stmt.step);
                op(code, VBC_OP_POP);
            }
            size_t jmp_at = code->len;
            op(code, VBC_OP_JMP);
            buf_le32(code, (int32_t)(top - (jmp_at + 4)));
        }
        c->loop_depth--;
        /* Patch break sites to end of loop, continue to the step block. */
        for (size_t i = saved_brk_n; i < c->brk_n; i++)
            buf_patch_s32(code, c->brk_sites[i],
                          (int32_t)(code->len - (c->brk_sites[i] + 3)));
        for (size_t i = saved_cont_n; i < c->cont_n; i++)
            buf_patch_s32(code, c->cont_sites[i],
                          (int32_t)(cont_target - (c->cont_sites[i] + 3)));
        c->brk_n = saved_brk_n;
        c->cont_n = saved_cont_n;
        scope_pop(c);
        break;
    }
    case VATR_NODE_BREAK:
    case VATR_NODE_CONTINUE: {
        if (c->loop_depth == 0) break; /* validated earlier; defensive */
        size_t at = code->len;
        op(code, VBC_OP_JMP);
        buf_le32(code, 0); /* patched when the enclosing loop finishes */
        if (s->kind == VATR_NODE_BREAK)
            push_site(&c->brk_sites, &c->brk_n, &c->brk_cap, at + 1);
        else
            push_site(&c->cont_sites, &c->cont_n, &c->cont_cap, at + 1);
        break;
    }

    case VATR_NODE_RETURN: {
        if (s->u.ret.value) {
            emit_expr(c, code, s->u.ret.value);
            op(code, VBC_OP_RET);
        } else {
            op(code, VBC_OP_RETV);
        }
        break;
    }

    case VATR_NODE_EXPR_STMT: {
        const VatrNode *e = s->u.expr_stmt.expr;
        emit_expr(c, code, e);
        const VatrType *t = e ? (const VatrType *)e->resolved : NULL;
        if (t && t->kind != VATR_TYPE_VOID) op(code, VBC_OP_POP);
        break;
    }

    case VATR_NODE_PARALLEL_FOR:
    case VATR_NODE_SPAWN:
    case VATR_NODE_SYNC:
        fail(c, s, "VM backend not supported yet (parallel_for/spawn/sync)");
        break;

    case VATR_NODE_CACHE_PAD:
        fail(c, s, "VM backend not supported yet (cache_line_pad)");
        break;

    case VATR_NODE_MATCH: {
        const VatrType *st = (const VatrType *)s->u.match.subject->resolved;
        const VatrEnumDef *edef = bc_enum_def_of(st);
        if (!edef) {
            fail(c, s, "VM backend: match subject is not an enum");
            break;
        }
        /* Store the subject pointer and tag in temporary local slots so both
         * remain accessible for payload extraction during the arms. */
        scope_push(c);
        uint16_t t_ptr = c->n_locals++;
        uint16_t t_tag = c->n_locals++;
        if (t_tag >= 65535) { fail(c, s, "VM backend: too many locals"); break; }
        emit_expr(c, code, s->u.match.subject); /* push enum ptr */
        op(code, VBC_OP_STORE);
        buf_le16(code, (uint16_t)t_ptr);
        op(code, VBC_OP_LOAD);
        buf_le16(code, (uint16_t)t_ptr);
        op(code, VBC_OP_GET_TAG);
        op(code, VBC_OP_STORE);
        buf_le16(code, (uint16_t)t_tag);

        size_t *jmp_at = (size_t *)vatr_arena_calloc(
            c->m->arena, s->u.match.arms.count ? s->u.match.arms.count : 1,
            sizeof(size_t));
        size_t njmp = 0;
        for (size_t i = 0; i < s->u.match.arms.count; i++) {
            const VatrNode *arm = s->u.match.arms.items[i];
            if (!arm->u.match_arm.is_wildcard) {
                /* tag == const?  else skip this arm */
                op(code, VBC_OP_LOAD);
                buf_le16(code, (uint16_t)t_tag);
                const VatrEnumVariantInfo *vi = bc_enum_variant(
                    c, edef, &arm->u.match_arm.variant_name);
                uint64_t tagv =
                    vi ? (uint64_t)(vi - edef->variants) : (uint64_t)-1;
                op(code, VBC_OP_PUSH_I64);
                buf_le64(code, tagv);
                op(code, VBC_OP_EQ);
                size_t jz_at = code->len;
                op(code, VBC_OP_JZ);
                buf_le32(code, 0); /* placeholder */
                /* bind payloads into fresh local slots */
                scope_push(c);
                for (size_t j = 0; j < arm->u.match_arm.bindings.count; j++) {
                    const VatrNode *b = arm->u.match_arm.bindings.items[j];
                    uint16_t slot = c->n_locals++;
                    if (slot >= 65535) {
                        fail(c, s, "VM backend: too many locals");
                        break;
                    }
                    scope_bind(c, &b->u.ident.name, slot);
                    const VatrEnumVariantInfo *vj =
                        vi && j < vi->payload_count ? vi : NULL;
                    size_t off = (vj && edef)
                                     ? edef->union_offset + vj->payload_offsets[j]
                                     : 0;
                    size_t sz = (vj && vj->payloads[j])
                                    ? vj->payloads[j]->size
                                    : 8;
                    op(code, VBC_OP_LOAD);
                    buf_le16(code, (uint16_t)t_ptr);
                    op(code, VBC_OP_GET_PAYLOAD);
                    buf_u8(code, (uint8_t)j);
                    buf_u8(code, (uint8_t)off);
                    buf_u8(code, (uint8_t)sz);
                    op(code, VBC_OP_STORE);
                    buf_le16(code, (uint16_t)slot);
                }
                emit_block(c, code, arm->u.match_arm.body);
                scope_pop(c);
                jmp_at[njmp++] = code->len;
                op(code, VBC_OP_JMP);
                buf_le32(code, 0); /* placeholder, patched to match.end */
                buf_patch_s32(code, jz_at + 1,
                              (int32_t)(code->len - (jz_at + 4)));
            } else {
                /* wildcard arm: always taken when reached */
                emit_block(c, code, arm->u.match_arm.body);
                jmp_at[njmp++] = code->len;
                op(code, VBC_OP_JMP);
                buf_le32(code, 0);
            }
        }
        size_t end = code->len;
        for (size_t i = 0; i < njmp; i++)
            buf_patch_s32(code, jmp_at[i] + 1, (int32_t)(end - (jmp_at[i] + 4)));
        scope_pop(c);
        break;
    }

    default:
        fail(c, s, "VM backend not supported yet (statement)");
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Module assembly                                                     */
/* ------------------------------------------------------------------ */

static VatrBcFunc *bc_add_func(VbcCtx *c, const VatrToken *name) {
    VatrBcModule *m = c->m;
    if (m->n_funcs == m->cap_funcs) {
        size_t nc = m->cap_funcs ? m->cap_funcs * 2 : 8;
        VatrBcFunc *nb = (VatrBcFunc *)vatr_arena_alloc(
            m->arena, nc * sizeof(VatrBcFunc));
        if (!nb) { c->failed = 1; return NULL; }
        if (m->funcs) memcpy(nb, m->funcs, m->n_funcs * sizeof(VatrBcFunc));
        m->funcs = nb;
        m->cap_funcs = nc;
    }
    /* record the function name (heap; parallel to m->funcs) */
    if (c->m->n_funcs == c->fn_cap) {
        size_t nc = c->fn_cap ? c->fn_cap * 2 : 8;
        VatrToken *nn = (VatrToken *)realloc(c->fnames,
                                             nc * sizeof(VatrToken));
        if (!nn) { c->failed = 1; return NULL; }
        c->fnames = nn;
        c->fn_cap = nc;
    }
    c->fnames[c->m->n_funcs] = *name;
    return &m->funcs[m->n_funcs++];
}

/* Register a function's slot (name + signature) without emitting its body.
 * All functions are declared in a first pass so that calls to functions
 * defined later in the program (forward references, e.g. a module entry that
 * calls a stdlib function) resolve. Extern declarations occupy no slot. */
static VatrBcFunc *bc_declare_func(VbcCtx *c, const VatrNode *fn) {
    if (c->failed) return NULL;
    if (fn->u.func.is_extern) return NULL;
    const VatrFuncSig *sig = vatr_hir_func_sig(c->hir, &fn->u.func.name);
    if (!sig) { fail(c, fn, "VM backend: missing function signature"); return NULL; }
    VatrBcFunc *f = bc_add_func(c, &fn->u.func.name);
    if (!f) return NULL;
    /* The bytecode function record stores n_params in a uint8_t. A function
     * with more than 255 parameters would truncate here and then the loop
     * below (bounded by sig->param_count) would write past param_types.
     * Reject it as a compile error instead of overflowing. */
    if (sig->param_count > 255) {
        fail(c, fn, "VM backend: function has more than 255 parameters");
        return NULL;
    }
    f->n_params = (uint8_t)sig->param_count;
    f->ret_type = vbc_type_of(sig->ret_type, fn, c);
    f->n_locals = f->n_params;
    f->param_types = (uint8_t *)vatr_arena_alloc(
        c->m->arena, f->n_params ? f->n_params : 1);
    for (size_t i = 0; i < sig->param_count; i++)
        f->param_types[i] = vbc_type_of(sig->params[i], fn, c);
    return f;
}

/* Emit a function's body into its already-declared slot. */
static void bc_emit_func(VbcCtx *c, const VatrNode *fn) {
    if (c->failed) return;
    if (fn->u.func.is_extern) return;
    int idx = bc_func_index(c, &fn->u.func.name);
    if (idx < 0) { fail(c, fn, "VM backend: function not declared"); return; }
    VatrBcFunc *f = &c->m->funcs[idx];

    /* set current function state */
    c->n_params = f->n_params;
    c->ret_type = f->ret_type;
    c->param_types = f->param_types;
    c->n_locals = f->n_locals;

    scope_push(c);
    for (size_t i = 0; i < fn->u.func.params.count; i++) {
        const VatrNode *p = fn->u.func.params.items[i];
        scope_bind(c, &p->u.param.name, (uint16_t)i);
    }

    Buf code;
    buf_init(&code);
    if (fn->u.func.body) emit_stmt(c, &code, fn->u.func.body);
    /* ensure the function ends with a return */
    if (code.len == 0 || (code.b[code.len - 1] != VBC_OP_RET &&
                          code.b[code.len - 1] != VBC_OP_RETV)) {
        op(&code, c->ret_type == VBC_T_VOID ? VBC_OP_RETV : VBC_OP_RET);
    }

    if (!c->failed) {
        f->n_locals = c->n_locals;
        f->code_offset = (uint32_t)c->m->code_len;
        f->code_len = (uint32_t)code.len;
        /* append to the shared code blob */
        VatrBcModule *m = c->m;
        if (m->code_len + code.len > m->cap_code) {
            size_t nc = m->cap_code ? m->cap_code * 2 : 256;
            while (nc < m->code_len + code.len) nc *= 2;
            uint8_t *nb = (uint8_t *)vatr_arena_alloc(m->arena, nc);
            if (!nb) { c->failed = 1; }
            else {
                if (m->code) memcpy(nb, m->code, m->code_len);
                m->code = nb;
                m->cap_code = nc;
            }
        }
        if (!c->failed) {
            memcpy(m->code + m->code_len, code.b, code.len);
            m->code_len += code.len;
        }
    }
    free(code.b);
    scope_pop(c);
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

VatrBcModule *vatr_bc_compile(const VatrHir *hir, VatrArena *arena,
                              VatrError *err) {
    VatrBcModule *m = (VatrBcModule *)vatr_arena_alloc(arena,
                                                       sizeof(VatrBcModule));
    if (!m) {
        vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0, "out of memory");
        return NULL;
    }
    memset(m, 0, sizeof(*m));
    m->arena = arena;

    VbcCtx c;
    memset(&c, 0, sizeof(c));
    c.m = m;
    c.hir = hir;
    c.err = err;

    const VatrNode *program = hir->program;
    const VatrNodeList *items = &program->u.program.items;

    /* first pass: declare every top-level function so calls to functions
     * defined later in the program resolve */
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *it = items->items[i];
        if (!it) continue;
        if (it->kind == VATR_NODE_FUNC) {
            bc_declare_func(&c, it);
        } else if (it->kind == VATR_NODE_KERNEL) {
            fail(&c, it, "VM backend not supported yet (kernel/GPU)");
        } else if (it->kind == VATR_NODE_STRUCT) {
            fail(&c, it, "VM backend not supported yet (struct)");
        }
    }

    /* second pass: emit each function body */
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *it = items->items[i];
        if (!it) continue;
        if (it->kind == VATR_NODE_FUNC) bc_emit_func(&c, it);
    }

    /* entry point = `main`, resolved by name */
    {
        const VatrToken main_name = {0};
        (void)main_name;
        static const char k_main[] = "main";
        m->entry = 0;
        int have_main = 0;
        for (size_t i = 0; i < m->n_funcs; i++) {
            if (c.fnames[i].length == 4 &&
                memcmp(c.fnames[i].start, k_main, 4) == 0) {
                m->entry = (uint32_t)i;
                have_main = 1;
                break;
            }
        }
        if (!have_main) fail(&c, program, "VM backend: no main function");
    }

    free(c.scopes);
    free(c.fnames);
    if (c.failed) return NULL;
    return m;
}

/* ------------------------------------------------------------------ */
/* Serialization                                                       */
/* ------------------------------------------------------------------ */

int vatr_bc_write(const VatrBcModule *m, const char *path, VatrError *err) {
    Buf out;
    buf_init(&out);

    buf_u8(&out, VATR_BC_MAGIC0);
    buf_u8(&out, VATR_BC_MAGIC1);
    buf_u8(&out, VATR_BC_MAGIC2);
    buf_u8(&out, VATR_BC_MAGIC3);
    buf_u8(&out, VATR_BC_VERSION);
    buf_u8(&out, 0); /* endian: little */
    buf_le32(&out, 0); /* reserved */
    buf_le32(&out, (uint32_t)m->n_consts);
    for (size_t i = 0; i < m->n_consts; i++) {
        buf_u8(&out, m->consts[i].tag);
        buf_le64(&out, m->consts[i].bits);
    }
    buf_le32(&out, (uint32_t)m->str_len);
    buf_bytes(&out, m->str_blob, m->str_len);
    buf_le32(&out, (uint32_t)m->code_len);
    buf_bytes(&out, m->code, m->code_len);
    buf_le32(&out, (uint32_t)m->n_funcs);
    for (size_t i = 0; i < m->n_funcs; i++) {
        const VatrBcFunc *f = &m->funcs[i];
        buf_le32(&out, f->code_offset);
        buf_u8(&out, f->n_params);
        buf_u8(&out, f->ret_type);
        buf_le32(&out, f->n_locals);
        buf_bytes(&out, f->param_types, f->n_params);
        buf_le32(&out, f->code_len);
    }
    buf_le32(&out, m->entry);

    if (out.oom) {
        free(out.b);
        vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0, "out of memory");
        return 1;
    }

    FILE *f = fopen(path, "wb");
    if (!f) {
        free(out.b);
        vatr_error_set(err, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                       "cannot open '%s' for writing", path);
        return 1;
    }
    size_t n = fwrite(out.b, 1, out.len, f);
    int ok = (n == out.len) && (fclose(f) == 0);
    free(out.b);
    if (!ok) {
        vatr_error_set(err, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                       "failed writing '%s'", path);
        return 1;
    }
    return 0;
}

void vatr_bc_free(VatrBcModule *m) {
    /* arena-backed; nothing to free */
    (void)m;
}
