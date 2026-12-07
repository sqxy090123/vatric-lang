#include "vatr_cuda.h"
#include "vatr_token.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* String builder (heap)                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
    int oom;
} SB;

static void sb_init(SB *sb) {
    sb->cap = 256;
    sb->len = 0;
    sb->oom = 0;
    sb->buf = (char *)malloc(sb->cap);
    if (!sb->buf) sb->oom = 1;
}

static void sb_ensure(SB *sb, size_t extra) {
    if (sb->oom) return;
    if (sb->len + extra + 1 > sb->cap) {
        size_t nc = sb->cap ? sb->cap * 2 : 256;
        while (nc < sb->len + extra + 1) nc *= 2;
        char *nb = (char *)realloc(sb->buf, nc);
        if (!nb) {
            sb->oom = 1;
            return;
        }
        sb->buf = nb;
        sb->cap = nc;
    }
}

static void sb_puts(SB *sb, const char *s) {
    if (!s) return;
    size_t n = strlen(s);
    sb_ensure(sb, n);
    if (sb->oom) return;
    memcpy(sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = '\0';
}

static void sb_putc(SB *sb, char c) {
    sb_ensure(sb, 1);
    if (sb->oom) return;
    sb->buf[sb->len++] = c;
    sb->buf[sb->len] = '\0';
}

static void sb_indent(SB *sb, int depth) {
    for (int i = 0; i < depth; i++) sb_puts(sb, "    ");
}

/* ------------------------------------------------------------------ */
/* Token helpers                                                       */
/* ------------------------------------------------------------------ */

static void put_lexeme(SB *sb, const VatrToken *t) {
    sb_ensure(sb, t->length);
    if (sb->oom) return;
    memcpy(sb->buf + sb->len, t->start, t->length);
    sb->len += t->length;
    sb->buf[sb->len] = '\0';
}

/* Map a binary operator token to its C operator text. Returns NULL if the
 * token is not a binary operator we can render (e.g. `::`). */
static const char *binop_text(VatrTokenKind k) {
    switch (k) {
    case VATR_TOK_PLUS: return "+";
    case VATR_TOK_MINUS: return "-";
    case VATR_TOK_STAR: return "*";
    case VATR_TOK_SLASH: return "/";
    case VATR_TOK_PERCENT: return "%";
    case VATR_TOK_EQEQ: return "==";
    case VATR_TOK_NEQ: return "!=";
    case VATR_TOK_LT: return "<";
    case VATR_TOK_GT: return ">";
    case VATR_TOK_LE: return "<=";
    case VATR_TOK_GE: return ">=";
    case VATR_TOK_ANDAND: return "&&";
    case VATR_TOK_OROR: return "||";
    case VATR_TOK_AMP: return "&";
    case VATR_TOK_PIPE: return "|";
    case VATR_TOK_CARET: return "^";
    case VATR_TOK_SHL: return "<<";
    case VATR_TOK_SHR: return ">>";
    case VATR_TOK_ASSIGN: return "=";
    default: return NULL;
    }
}

/* ------------------------------------------------------------------ */
/* Type rendering                                                      */
/* ------------------------------------------------------------------ */

static void render_type(SB *sb, const VatrNode *t) {
    if (!t) return;
    switch (t->kind) {
    case VATR_NODE_TYPE_IDENT: {
        const char *n = t->u.type_ident.name.start;
        size_t len = t->u.type_ident.name.length;
        if (len == 2 && memcmp(n, "i8", 2) == 0) sb_puts(sb, "signed char");
        else if (len == 3 && memcmp(n, "i16", 3) == 0) sb_puts(sb, "short");
        else if (len == 3 && memcmp(n, "i32", 3) == 0) sb_puts(sb, "int");
        else if (len == 3 && memcmp(n, "i64", 3) == 0) sb_puts(sb, "long long");
        else if (len == 2 && memcmp(n, "u8", 2) == 0) sb_puts(sb, "unsigned char");
        else if (len == 3 && memcmp(n, "u16", 3) == 0) sb_puts(sb, "unsigned short");
        else if (len == 3 && memcmp(n, "u32", 3) == 0) sb_puts(sb, "unsigned int");
        else if (len == 3 && memcmp(n, "u64", 3) == 0) sb_puts(sb, "unsigned long long");
        else if (len == 3 && memcmp(n, "f32", 3) == 0) sb_puts(sb, "float");
        else if (len == 3 && memcmp(n, "f64", 3) == 0) sb_puts(sb, "double");
        else if (len == 3 && memcmp(n, "int", 3) == 0) sb_puts(sb, "int");
        else if (len == 5 && memcmp(n, "float", 5) == 0) sb_puts(sb, "float");
        else if (len == 4 && memcmp(n, "bool", 4) == 0) sb_puts(sb, "bool");
        else if (len == 4 && memcmp(n, "void", 4) == 0) sb_puts(sb, "void");
        else sb_puts(sb, n ? "int" : "int");
        break;
    }
    case VATR_NODE_TYPE_PTR:
        render_type(sb, t->u.type_ptr.pointee);
        sb_puts(sb, "*");
        break;
    case VATR_NODE_TYPE_ARRAY:
        render_type(sb, t->u.type_array.elem);
        sb_puts(sb, "*"); /* array params decay to pointers */
        break;
    default:
        sb_puts(sb, "int");
        break;
    }
}

/* Render a C `sizeof(...)` for a type node's pointee, used by the host
 * skeleton to size cudaMalloc. */
static void render_sizeof_pointee(SB *sb, const VatrNode *ptr_type) {
    if (!ptr_type || ptr_type->kind != VATR_NODE_TYPE_PTR) {
        sb_puts(sb, "sizeof(float)");
        return;
    }
    sb_puts(sb, "sizeof(");
    render_type(sb, ptr_type->u.type_ptr.pointee);
    sb_puts(sb, ")");
}

/* ------------------------------------------------------------------ */
/* Expression rendering                                                */
/* ------------------------------------------------------------------ */

static void render_expr(SB *sb, const VatrNode *e) {
    if (!e) return;
    switch (e->kind) {
    case VATR_NODE_INT_LIT:
        put_lexeme(sb, &e->u.int_lit.tok);
        break;
    case VATR_NODE_FLOAT_LIT:
        put_lexeme(sb, &e->u.float_lit.tok);
        break;
    case VATR_NODE_BOOL_LIT:
        sb_puts(sb, e->u.bool_lit.value ? "true" : "false");
        break;
    case VATR_NODE_STRING_LIT:
        sb_puts(sb, "\"");
        put_lexeme(sb, &e->u.string_lit.tok);
        sb_puts(sb, "\"");
        break;
    case VATR_NODE_IDENT:
        put_lexeme(sb, &e->u.ident.name);
        break;
    case VATR_NODE_BINARY: {
        const char *op = binop_text(e->u.binary.op);
        sb_putc(sb, '(');
        render_expr(sb, e->u.binary.lhs);
        if (op) {
            sb_putc(sb, ' ');
            sb_puts(sb, op);
            sb_putc(sb, ' ');
        } else {
            sb_puts(sb, " ? ");
        }
        render_expr(sb, e->u.binary.rhs);
        sb_putc(sb, ')');
        break;
    }
    case VATR_NODE_UNARY: {
        const char *op = NULL;
        switch (e->u.unary.op) {
        case VATR_TOK_BANG: op = "!"; break;
        case VATR_TOK_MINUS: op = "-"; break;
        case VATR_TOK_PLUS: op = "+"; break;
        case VATR_TOK_TILDE: op = "~"; break;
        default: break;
        }
        sb_putc(sb, '(');
        if (op) sb_puts(sb, op);
        render_expr(sb, e->u.unary.operand);
        sb_putc(sb, ')');
        break;
    }
    case VATR_NODE_CALL: {
        render_expr(sb, e->u.call.callee);
        sb_putc(sb, '(');
        for (size_t i = 0; i < e->u.call.args.count; i++) {
            if (i) sb_puts(sb, ", ");
            render_expr(sb, e->u.call.args.items[i]);
        }
        sb_putc(sb, ')');
        break;
    }
    case VATR_NODE_FIELD:
        render_expr(sb, e->u.field.base);
        sb_puts(sb, e->u.field.via_arrow ? "->" : ".");
        put_lexeme(sb, &e->u.field.field);
        break;
    case VATR_NODE_INDEX:
        render_expr(sb, e->u.index.base);
        sb_putc(sb, '[');
        render_expr(sb, e->u.index.index);
        sb_putc(sb, ']');
        break;
    case VATR_NODE_SPAWN:
        sb_puts(sb, "/* spawn: not supported in CUDA kernel */ 0");
        break;
    case VATR_NODE_SYNC:
        sb_puts(sb, "/* sync: not supported in CUDA kernel */ 0");
        break;
    default:
        sb_puts(sb, "0");
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Pointer read/write detection (host skeleton H2D/D2H heuristics)     */
/* ------------------------------------------------------------------ */

typedef struct {
    char *names;      /* array of names */
    size_t count;
    size_t cap;
    int *written;     /* parallel flags */
    int *read;        /* parallel flags */
    int oom;
} PtrSet;

static void ps_init(PtrSet *ps) {
    ps->names = NULL;
    ps->count = 0;
    ps->cap = 0;
    ps->written = NULL;
    ps->read = NULL;
    ps->oom = 0;
}

static void ps_ensure(PtrSet *ps) {
    if (ps->count < ps->cap) return;
    size_t nc = ps->cap ? ps->cap * 2 : 4;
    /* Grow three parallel arrays. realloc frees the old block as soon as it
     * succeeds, so a later failure must not leave the earlier results dangling.
     * Commit each successful realloc to ps immediately (via a temp), and only
     * set oom when one actually fails -- at that point the already-grown arrays
     * are consistent and every ps-> pointer is valid (never the freed old one). */
    char *nn = (char *)realloc(ps->names, nc * 64);
    if (!nn) { ps->oom = 1; return; }
    ps->names = nn;
    int *nw = (int *)realloc(ps->written, nc * sizeof(int));
    if (!nw) { ps->oom = 1; return; }
    ps->written = nw;
    int *nr = (int *)realloc(ps->read, nc * sizeof(int));
    if (!nr) { ps->oom = 1; return; }
    ps->read = nr;
    ps->cap = nc;
}

static int ps_add(PtrSet *ps, const VatrToken *name) {
    ps_ensure(ps);
    if (ps->oom) return -1;
    size_t idx = ps->count++;
    memset(ps->names + idx * 64, 0, 64);
    size_t n = name->length < 63 ? name->length : 63;
    memcpy(ps->names + idx * 64, name->start, n);
    ps->written[idx] = 0;
    ps->read[idx] = 0;
    return (int)idx;
}

static int ps_lookup(const PtrSet *ps, const VatrToken *name) {
    for (size_t i = 0; i < ps->count; i++) {
        if (strlen(ps->names + i * 64) == name->length &&
            memcmp(ps->names + i * 64, name->start, name->length) == 0)
            return (int)i;
    }
    return -1;
}

static void scan_expr(PtrSet *ps, const VatrNode *e, int lvalue) {
    if (!e) return;
    switch (e->kind) {
    case VATR_NODE_IDENT: {
        int idx = ps_lookup(ps, &e->u.ident.name);
        if (idx >= 0 && !lvalue) ps->read[idx] = 1;
        break;
    }
    case VATR_NODE_BINARY: {
        if (e->u.binary.op == VATR_TOK_ASSIGN) {
            scan_expr(ps, e->u.binary.rhs, 0);
            scan_expr(ps, e->u.binary.lhs, 1);
            /* mark the assigned base as written */
            const VatrNode *lhs = e->u.binary.lhs;
            if (lhs && lhs->kind == VATR_NODE_IDENT) {
                int idx = ps_lookup(ps, &lhs->u.ident.name);
                if (idx >= 0) ps->written[idx] = 1;
            } else if (lhs && lhs->kind == VATR_NODE_INDEX) {
                const VatrNode *base = lhs->u.index.base;
                if (base && base->kind == VATR_NODE_IDENT) {
                    int idx = ps_lookup(ps, &base->u.ident.name);
                    if (idx >= 0) ps->written[idx] = 1;
                }
            } else if (lhs && lhs->kind == VATR_NODE_FIELD) {
                const VatrNode *base = lhs->u.field.base;
                if (base && base->kind == VATR_NODE_IDENT) {
                    int idx = ps_lookup(ps, &base->u.ident.name);
                    if (idx >= 0) ps->written[idx] = 1;
                }
            }
        } else {
            scan_expr(ps, e->u.binary.lhs, 0);
            scan_expr(ps, e->u.binary.rhs, 0);
        }
        break;
    }
    case VATR_NODE_UNARY:
        scan_expr(ps, e->u.unary.operand, 0);
        break;
    case VATR_NODE_CALL: {
        scan_expr(ps, e->u.call.callee, 0);
        for (size_t i = 0; i < e->u.call.args.count; i++)
            scan_expr(ps, e->u.call.args.items[i], 0);
        break;
    }
    case VATR_NODE_FIELD:
        scan_expr(ps, e->u.field.base, lvalue);
        break;
    case VATR_NODE_INDEX:
        scan_expr(ps, e->u.index.base, lvalue);
        scan_expr(ps, e->u.index.index, 0);
        break;
    case VATR_NODE_SPAWN:
        scan_expr(ps, e->u.spawn.call, 0);
        break;
    case VATR_NODE_SYNC:
        scan_expr(ps, e->u.sync.handle, 0);
        break;
    default:
        break;
    }
}

static void scan_stmt(PtrSet *ps, const VatrNode *s);

static void scan_block(PtrSet *ps, const VatrNode *block) {
    if (!block || block->kind != VATR_NODE_BLOCK) return;
    for (size_t i = 0; i < block->u.block.stmts.count; i++)
        scan_stmt(ps, block->u.block.stmts.items[i]);
}

static void scan_stmt(PtrSet *ps, const VatrNode *s) {
    if (!s) return;
    switch (s->kind) {
    case VATR_NODE_BLOCK:
        scan_block(ps, s);
        break;
    case VATR_NODE_LET:
        scan_expr(ps, s->u.let.init, 0);
        break;
    case VATR_NODE_IF:
        scan_expr(ps, s->u.if_stmt.cond, 0);
        scan_block(ps, s->u.if_stmt.then_body);
        scan_block(ps, s->u.if_stmt.else_body);
        break;
    case VATR_NODE_WHILE:
        scan_expr(ps, s->u.while_stmt.cond, 0);
        scan_block(ps, s->u.while_stmt.body);
        break;
    case VATR_NODE_FOR:
        scan_stmt(ps, s->u.for_stmt.init);
        scan_expr(ps, s->u.for_stmt.cond, 0);
        scan_expr(ps, s->u.for_stmt.step, 0);
        scan_block(ps, s->u.for_stmt.body);
        break;
    case VATR_NODE_RETURN:
        scan_expr(ps, s->u.ret.value, 0);
        break;
    case VATR_NODE_PARALLEL_FOR:
        scan_block(ps, s->u.parallel_for.body);
        break;
    case VATR_NODE_EXPR_STMT:
        scan_expr(ps, s->u.expr_stmt.expr, 0);
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Statement / kernel emission                                         */
/* ------------------------------------------------------------------ */

typedef struct {
    SB *sb;
    int parallel_depth; /* >0 when inside a parallel_for */
} EmitCtx;

static void emit_stmt(EmitCtx *cx, const VatrNode *s, int depth);

/* open_indent: 1 => indent before the `{` (standalone block statement);
 *              0 => `{` follows the control-flow header directly. */
static void emit_block(EmitCtx *cx, const VatrNode *block, int depth,
                       int open_indent) {
    if (open_indent) sb_indent(cx->sb, depth);
    sb_puts(cx->sb, "{\n");
    if (block && block->kind == VATR_NODE_BLOCK) {
        for (size_t i = 0; i < block->u.block.stmts.count; i++)
            emit_stmt(cx, block->u.block.stmts.items[i], depth + 1);
    }
    sb_indent(cx->sb, depth);
    sb_puts(cx->sb, "}\n");
}

static void emit_stmt(EmitCtx *cx, const VatrNode *s, int depth) {
    SB *sb = cx->sb;
    if (!s) return;
    switch (s->kind) {
    case VATR_NODE_BLOCK:
        emit_block(cx, s, depth, 1);
        break;

    case VATR_NODE_LET: {
        sb_indent(sb, depth);
        if (s->u.let.type) {
            render_type(sb, s->u.let.type);
            sb_putc(sb, ' ');
        } else {
            sb_puts(sb, "auto "); /* inferred `var` */
        }
        put_lexeme(sb, &s->u.let.name);
        if (s->u.let.init) {
            sb_puts(sb, " = ");
            render_expr(sb, s->u.let.init);
        }
        sb_puts(sb, ";\n");
        break;
    }

    case VATR_NODE_IF: {
        sb_indent(sb, depth);
        sb_puts(sb, "if (");
        render_expr(sb, s->u.if_stmt.cond);
        sb_puts(sb, ") ");
        emit_block(cx, s->u.if_stmt.then_body, depth, 0);
        if (s->u.if_stmt.else_body) {
            sb_indent(sb, depth);
            sb_puts(sb, "else ");
            emit_block(cx, s->u.if_stmt.else_body, depth, 0);
        }
        break;
    }

    case VATR_NODE_WHILE: {
        sb_indent(sb, depth);
        sb_puts(sb, "while (");
        render_expr(sb, s->u.while_stmt.cond);
        sb_puts(sb, ") ");
        emit_block(cx, s->u.while_stmt.body, depth, 0);
        break;
    }

    case VATR_NODE_FOR: {
        sb_indent(sb, depth);
        sb_puts(sb, "for (");
        /* init can be a LET statement; render inline */
        if (s->u.for_stmt.init && s->u.for_stmt.init->kind == VATR_NODE_LET) {
            if (s->u.for_stmt.init->u.let.type)
                render_type(sb, s->u.for_stmt.init->u.let.type);
            else
                sb_puts(sb, "auto ");
            put_lexeme(sb, &s->u.for_stmt.init->u.let.name);
            sb_puts(sb, " = ");
            render_expr(sb, s->u.for_stmt.init->u.let.init);
        } else if (s->u.for_stmt.init) {
            render_expr(sb, s->u.for_stmt.init);
        }
        sb_puts(sb, "; ");
        render_expr(sb, s->u.for_stmt.cond);
        sb_puts(sb, "; ");
        render_expr(sb, s->u.for_stmt.step);
        sb_puts(sb, ") ");
        emit_block(cx, s->u.for_stmt.body, depth, 0);
        break;
    }

    case VATR_NODE_RETURN: {
        sb_indent(sb, depth);
        sb_puts(sb, "return");
        if (s->u.ret.value) {
            sb_putc(sb, ' ');
            render_expr(sb, s->u.ret.value);
        }
        sb_puts(sb, ";\n");
        break;
    }

    case VATR_NODE_PARALLEL_FOR: {
        /* Canonical CUDA thread-index mapping:
         *   int i = (start) + blockIdx.x*blockDim.x + threadIdx.x;
         *   if (i < (end)) { body }
         * A single grid-stride pass with a boundary check. */
        sb_indent(sb, depth);
        sb_puts(sb, "int ");
        put_lexeme(sb, &s->u.parallel_for.var);
        sb_puts(sb, " = ");
        if (s->u.parallel_for.start) {
            sb_puts(sb, "(");
            render_expr(sb, s->u.parallel_for.start);
            sb_puts(sb, ") + ");
        }
        sb_puts(sb, "blockIdx.x * blockDim.x + threadIdx.x;\n");
        sb_indent(sb, depth);
        sb_puts(sb, "if (");
        put_lexeme(sb, &s->u.parallel_for.var);
        sb_puts(sb, " < (");
        render_expr(sb, s->u.parallel_for.end);
        sb_puts(sb, ")) ");
        cx->parallel_depth++;
        emit_block(cx, s->u.parallel_for.body, depth, 0);
        cx->parallel_depth--;
        break;
    }

    case VATR_NODE_EXPR_STMT: {
        sb_indent(sb, depth);
        render_expr(sb, s->u.expr_stmt.expr);
        sb_puts(sb, ";\n");
        break;
    }

    case VATR_NODE_CACHE_PAD:
        sb_indent(sb, depth);
        sb_puts(sb, "/* cache_line_pad */\n");
        break;

    default:
        sb_indent(sb, depth);
        sb_puts(sb, "/* unsupported statement in CUDA kernel */\n");
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Kernel + host emission                                              */
/* ------------------------------------------------------------------ */

/* Find the first parallel_for inside a kernel body and return its end
 * expression, used by the host skeleton as the element count. */
static const VatrNode *find_pf_end(const VatrNode *block, int *found) {
    if (!block || block->kind != VATR_NODE_BLOCK) return NULL;
    for (size_t i = 0; i < block->u.block.stmts.count; i++) {
        const VatrNode *s = block->u.block.stmts.items[i];
        if (!s) continue;
        if (s->kind == VATR_NODE_PARALLEL_FOR) {
            if (found) *found = 1;
            return s->u.parallel_for.end;
        }
        const VatrNode *r = NULL;
        if (s->kind == VATR_NODE_BLOCK) r = find_pf_end(s, found);
        else if (s->kind == VATR_NODE_IF) {
            r = find_pf_end(s->u.if_stmt.then_body, found);
            if (!r) r = find_pf_end(s->u.if_stmt.else_body, found);
        } else if (s->kind == VATR_NODE_WHILE)
            r = find_pf_end(s->u.while_stmt.body, found);
        else if (s->kind == VATR_NODE_FOR)
            r = find_pf_end(s->u.for_stmt.body, found);
        if (r) return r;
    }
    return NULL;
}

/* Emit one __global__ function per kernel. */
static void emit_kernel(SB *sb, const VatrNode *kn) {
    sb_puts(sb, "__global__ void ");
    put_lexeme(sb, &kn->u.kernel.name);
    sb_puts(sb, "(");
    for (size_t i = 0; i < kn->u.kernel.params.count; i++) {
        if (i) sb_puts(sb, ", ");
        const VatrNode *param = kn->u.kernel.params.items[i];
        render_type(sb, param->u.param.type);
        sb_putc(sb, ' ');
        put_lexeme(sb, &param->u.param.name);
    }
    sb_puts(sb, ") {\n");
    EmitCtx cx;
    cx.sb = sb;
    cx.parallel_depth = 0;
    if (kn->u.kernel.body && kn->u.kernel.body->kind == VATR_NODE_BLOCK) {
        for (size_t i = 0; i < kn->u.kernel.body->u.block.stmts.count; i++)
            emit_stmt(&cx, kn->u.kernel.body->u.block.stmts.items[i], 1);
    }
    sb_puts(sb, "}\n\n");
}

/* Emit a `__global__` forward declaration for a kernel (used by the host
 * skeleton so it can reference the kernel without including the .cu). */
static void emit_kernel_proto(SB *sb, const VatrNode *kn) {
    sb_puts(sb, "__global__ void ");
    put_lexeme(sb, &kn->u.kernel.name);
    sb_puts(sb, "(");
    for (size_t i = 0; i < kn->u.kernel.params.count; i++) {
        if (i) sb_puts(sb, ", ");
        const VatrNode *param = kn->u.kernel.params.items[i];
        render_type(sb, param->u.param.type);
        sb_putc(sb, ' ');
        put_lexeme(sb, &param->u.param.name);
    }
    sb_puts(sb, ");\n");
}

/* Emit the host-side launch skeleton for one kernel. */
static void emit_host(SB *sb, const VatrNode *kn) {
    const VatrNodeList *params = &kn->u.kernel.params;

    /* Collect pointer params (they need cudaMalloc / cudaMemcpy). */
    PtrSet ps;
    ps_init(&ps);
    for (size_t i = 0; i < params->count; i++) {
        const VatrNode *pt = params->items[i]->u.param.type;
        if (pt && pt->kind == VATR_NODE_TYPE_PTR)
            ps_add(&ps, &params->items[i]->u.param.name);
    }

    /* Scan kernel body for read/write usage of pointer params. */
    scan_block(&ps, kn->u.kernel.body);

    /* Element count: the parallel_for end expression, or 1. */
    int found = 0;
    const VatrNode *count = find_pf_end(kn->u.kernel.body, &found);
    (void)found;

    SB c;
    sb_init(&c);

    sb_puts(&c, "void host_");
    put_lexeme(&c, &kn->u.kernel.name);
    sb_puts(&c, "(");
    for (size_t i = 0; i < params->count; i++) {
        if (i) sb_puts(&c, ", ");
        const VatrNode *param = params->items[i];
        render_type(&c, param->u.param.type);
        sb_putc(&c, ' ');
        put_lexeme(&c, &param->u.param.name);
    }
    sb_puts(&c, ") {\n");
    sb_puts(&c, "    if (");
    if (count) render_expr(&c, count);
    else sb_puts(&c, "0");
    sb_puts(&c, " <= 0) return;\n");
    sb_puts(&c, "    int block = 256;\n");
    sb_puts(&c, "    int grid = (");
    if (count) render_expr(&c, count);
    else sb_puts(&c, "1");
    sb_puts(&c, " + block - 1) / block;\n\n");

    /* Device allocations + H2D copies. */
    for (size_t i = 0; i < ps.count; i++) {
        sb_puts(&c, "    ");
        render_type(&c, params->items[i]->u.param.type);
        sb_puts(&c, " d_");
        sb_puts(&c, ps.names + i * 64);
        sb_puts(&c, ";\n");
    }
    for (size_t i = 0; i < ps.count; i++) {
        sb_puts(&c, "    cudaMalloc((void**)&d_");
        sb_puts(&c, ps.names + i * 64);
        sb_puts(&c, ", (");
        if (count) render_expr(&c, count);
        else sb_puts(&c, "1");
        sb_puts(&c, ") * ");
        render_sizeof_pointee(&c, params->items[i]->u.param.type);
        sb_puts(&c, ");\n");
    }
    for (size_t i = 0; i < ps.count; i++) {
        if (!ps.read[i]) continue; /* only copy host->device for read inputs */
        sb_puts(&c, "    cudaMemcpy(d_");
        sb_puts(&c, ps.names + i * 64);
        sb_puts(&c, ", ");
        sb_puts(&c, ps.names + i * 64);
        sb_puts(&c, ", (");
        if (count) render_expr(&c, count);
        else sb_puts(&c, "1");
        sb_puts(&c, ") * ");
        render_sizeof_pointee(&c, params->items[i]->u.param.type);
        sb_puts(&c, ", cudaMemcpyHostToDevice);\n");
    }

    /* Kernel launch. */
    sb_puts(&c, "\n    ");
    put_lexeme(&c, &kn->u.kernel.name);
    sb_puts(&c, "<<<grid, block>>>(");
    for (size_t i = 0; i < params->count; i++) {
        if (i) sb_puts(&c, ", ");
        const VatrNode *pt = params->items[i]->u.param.type;
        if (pt && pt->kind == VATR_NODE_TYPE_PTR) {
            sb_puts(&c, "d_");
            put_lexeme(&c, &params->items[i]->u.param.name);
        } else {
            put_lexeme(&c, &params->items[i]->u.param.name);
        }
    }
    sb_puts(&c, ");\n");
    sb_puts(&c, "    cudaDeviceSynchronize();\n");

    /* D2H copies for written pointers. */
    for (size_t i = 0; i < ps.count; i++) {
        if (!ps.written[i]) continue;
        sb_puts(&c, "    cudaMemcpy(");
        sb_puts(&c, ps.names + i * 64);
        sb_puts(&c, ", d_");
        sb_puts(&c, ps.names + i * 64);
        sb_puts(&c, ", (");
        if (count) render_expr(&c, count);
        else sb_puts(&c, "1");
        sb_puts(&c, ") * ");
        render_sizeof_pointee(&c, params->items[i]->u.param.type);
        sb_puts(&c, ", cudaMemcpyDeviceToHost);\n");
    }

    /* Free device buffers. */
    for (size_t i = 0; i < ps.count; i++) {
        sb_puts(&c, "    cudaFree(d_");
        sb_puts(&c, ps.names + i * 64);
        sb_puts(&c, ");\n");
    }
    sb_puts(&c, "}\n\n");

    sb_puts(sb, c.buf);
    free(c.buf);
    free(ps.names);
    free(ps.written);
    free(ps.read);
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

int vatr_cuda_emit(const VatrNode *program, VatrArena *arena,
                   VatrCudaResult *out, VatrError *err) {
    (void)arena;
    if (!out) return 1;
    memset(out, 0, sizeof(*out));
    if (!program || program->kind != VATR_NODE_PROGRAM) {
        if (err)
            vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0,
                           "invalid program for CUDA emission");
        return 1;
    }

    SB cu, host;
    sb_init(&cu);
    sb_init(&host);

    sb_puts(&cu, "// Generated by vatricc --emit-cuda (skeleton)\n");
    sb_puts(&cu, "// Requires CUDA toolkit to compile.\n");
    sb_puts(&cu, "#include <cuda_runtime.h>\n\n");

    sb_puts(&host, "// Generated by vatricc --emit-cuda (host skeleton)\n");
    sb_puts(&host, "// Requires CUDA toolkit to compile.\n");
    sb_puts(&host, "#include <cuda_runtime.h>\n\n");

    const VatrNodeList *items = &program->u.program.items;
    size_t kernels = 0;
    /* host skeleton needs the kernel prototypes up front */
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *it = items->items[i];
        if (it && it->kind == VATR_NODE_KERNEL)
            emit_kernel_proto(&host, it);
    }
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *it = items->items[i];
        if (!it) continue;
        if (it->kind == VATR_NODE_KERNEL) {
            emit_kernel(&cu, it);
            emit_host(&host, it);
            kernels++;
        }
    }

    if (kernels == 0) {
        if (err)
            vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0,
                           "no kernel definitions found; --emit-cuda requires "
                           "at least one top-level 'kernel'");
        free(cu.buf);
        free(host.buf);
        return 1;
    }

    if (cu.oom || host.oom) {
        if (err)
            vatr_error_set(err, VATR_ERR_CODEGEN, 0, 0, "out of memory");
        free(cu.buf);
        free(host.buf);
        return 1;
    }

    out->cu_source = cu.buf;
    out->host_source = host.buf;
    out->kernel_count = kernels;
    return 0;
}
