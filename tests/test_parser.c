#include "vatr_arena.h"
#include "vatr_ast.h"
#include "vatr_lexer.h"
#include "vatr_parser.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        g_checks++;                                                       \
        if (!(cond)) {                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                 \
        }                                                                 \
    } while (0)

#define CHECK_EQ(a, b)                                                          \
    do {                                                                        \
        long _a = (long)(a), _b = (long)(b);                                    \
        g_checks++;                                                             \
        if (_a != _b) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s==%ld but %s==%ld\n",                \
                    __FILE__, __LINE__, #a, _a, #b, _b);                        \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

typedef struct {
    VatrArena *arena;
    VatrParseResult par;
} PCtx;

static PCtx parse_str(const char *src) {
    PCtx c;
    c.arena = vatr_arena_create(0);
    VatrLexResult lex = vatr_lex(src, strlen(src), c.arena);
    c.par = vatr_parse(lex.tokens, lex.token_count, c.arena);
    return c;
}

static void pctx_free(PCtx *c) { vatr_arena_destroy(c->arena); }

static VatrNode *item(PCtx *c, size_t i) {
    return c->par.program->u.program.items.items[i];
}

static VatrNode *stmt(VatrNode *block, size_t i) {
    return block->u.block.stmts.items[i];
}

static void check_lexeme(const VatrToken *t, const char *s) {
    if (t->length != strlen(s) || memcmp(t->start, s, t->length) != 0) {
        fprintf(stderr, "FAIL: lexeme != '%s'\n", s);
        g_failures++;
    }
}

static void check_type_ident(const VatrNode *n, const char *name) {
    if (!n || n->kind != VATR_NODE_TYPE_IDENT) {
        fprintf(stderr, "FAIL: not a type_ident\n");
        g_failures++;
        return;
    }
    check_lexeme(&n->u.type_ident.name, name);
}

/* --- tests ------------------------------------------------------------ */

static void test_empty_program(void) {
    PCtx c = parse_str("");
    CHECK_EQ(c.par.program->u.program.items.count, 0);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_func_no_params(void) {
    PCtx c = parse_str("void main() {}");
    CHECK_EQ(c.par.program->u.program.items.count, 1);
    VatrNode *f = item(&c, 0);
    CHECK_EQ(f->kind, VATR_NODE_FUNC);
    check_lexeme(&f->u.func.name, "main");
    CHECK_EQ(f->u.func.params.count, 0);
    check_type_ident(f->u.func.ret_type, "void");
    CHECK_EQ(f->u.func.access, VATR_ACCESS_PUBLIC);
    CHECK(f->u.func.body && f->u.func.body->kind == VATR_NODE_BLOCK);
    CHECK_EQ(f->u.func.body->u.block.stmts.count, 0);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_func_public_ret(void) {
    PCtx c = parse_str("public u64 fact(u64 n) { return n; }");
    VatrNode *f = item(&c, 0);
    CHECK_EQ(f->kind, VATR_NODE_FUNC);
    CHECK_EQ(f->u.func.access, VATR_ACCESS_PUBLIC);
    check_type_ident(f->u.func.ret_type, "u64");
    CHECK_EQ(f->u.func.params.count, 1);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_func_private(void) {
    PCtx c = parse_str("private int helper(int a) { return a; }");
    VatrNode *f = item(&c, 0);
    CHECK_EQ(f->u.func.access, VATR_ACCESS_PRIVATE);
    check_type_ident(f->u.func.ret_type, "int");
    CHECK_EQ(f->u.func.params.count, 1);
    check_lexeme(&f->u.func.params.items[0]->u.param.name, "a");
    check_type_ident(f->u.func.params.items[0]->u.param.type, "int");
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_func_params_types(void) {
    PCtx c = parse_str("public u64 add(u64 a, u64 b) { return a + b; }");
    VatrNode *f = item(&c, 0);
    CHECK_EQ(f->u.func.params.count, 2);
    VatrNode *p0 = f->u.func.params.items[0];
    VatrNode *p1 = f->u.func.params.items[1];
    CHECK_EQ(p0->kind, VATR_NODE_PARAM);
    check_lexeme(&p0->u.param.name, "a");
    check_type_ident(p0->u.param.type, "u64");
    check_lexeme(&p1->u.param.name, "b");
    check_type_ident(p1->u.param.type, "u64");
    check_type_ident(f->u.func.ret_type, "u64");
    VatrNode *ret = stmt(f->u.func.body, 0);
    CHECK_EQ(ret->kind, VATR_NODE_RETURN);
    CHECK(ret->u.ret.value && ret->u.ret.value->kind == VATR_NODE_BINARY);
    CHECK_EQ(ret->u.ret.value->u.binary.op, VATR_TOK_PLUS);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_kernel(void) {
    PCtx c = parse_str("kernel mine(u64* p) {}");
    VatrNode *k = item(&c, 0);
    CHECK_EQ(k->kind, VATR_NODE_KERNEL);
    check_lexeme(&k->u.kernel.name, "mine");
    CHECK_EQ(k->u.kernel.params.count, 1);
    VatrNode *p = k->u.kernel.params.items[0];
    CHECK_EQ(p->u.param.type->kind, VATR_NODE_TYPE_PTR);
    check_type_ident(p->u.param.type->u.type_ptr.pointee, "u64");
    CHECK_EQ(k->u.kernel.access, VATR_ACCESS_PUBLIC);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_kernel_access(void) {
    PCtx c = parse_str("public kernel vec_add(float* a, float* b, int n) {}");
    VatrNode *k = item(&c, 0);
    CHECK_EQ(k->kind, VATR_NODE_KERNEL);
    CHECK_EQ(k->u.kernel.access, VATR_ACCESS_PUBLIC);
    check_lexeme(&k->u.kernel.name, "vec_add");
    CHECK_EQ(k->u.kernel.params.count, 3);
    /* postfix pointer `float*` must be parsed as a pointer type */
    CHECK_EQ(k->u.kernel.params.items[0]->u.param.type->kind,
             VATR_NODE_TYPE_PTR);
    check_type_ident(k->u.kernel.params.items[0]->u.param.type->u.type_ptr
                         .pointee,
                     "float");
    CHECK_EQ(k->u.kernel.params.items[1]->u.param.type->kind,
             VATR_NODE_TYPE_PTR);
    check_type_ident(k->u.kernel.params.items[1]->u.param.type->u.type_ptr
                         .pointee,
                     "float");
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_postfix_ptr_func_param(void) {
    /* `float*` (postfix) is accepted in ordinary functions too */
    PCtx c = parse_str("void f(float* p) { }");
    VatrNode *f = item(&c, 0);
    CHECK_EQ(f->kind, VATR_NODE_FUNC);
    CHECK_EQ(f->u.func.params.count, 1);
    CHECK_EQ(f->u.func.params.items[0]->u.param.type->kind,
             VATR_NODE_TYPE_PTR);
    check_type_ident(f->u.func.params.items[0]->u.param.type->u.type_ptr
                         .pointee,
                     "float");
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_struct_layout_full(void) {
    PCtx c = parse_str(
        "struct Foo layout(align=64, pack=1) { public u64 a; private u32 b; }");
    VatrNode *s = item(&c, 0);
    CHECK_EQ(s->kind, VATR_NODE_STRUCT);
    check_lexeme(&s->u.strukt.name, "Foo");
    CHECK_EQ(s->u.strukt.has_layout, 1);
    CHECK_EQ(s->u.strukt.layout.has_align, 1);
    CHECK_EQ(s->u.strukt.layout.align, 64);
    CHECK_EQ(s->u.strukt.layout.has_pack, 1);
    CHECK_EQ(s->u.strukt.layout.pack, 1);
    CHECK_EQ(s->u.strukt.fields.count, 2);
    VatrNode *f0 = s->u.strukt.fields.items[0];
    VatrNode *f1 = s->u.strukt.fields.items[1];
    check_lexeme(&f0->u.struct_field.name, "a");
    check_lexeme(&f1->u.struct_field.name, "b");
    CHECK_EQ(f0->u.struct_field.access, VATR_ACCESS_PUBLIC);
    CHECK_EQ(f1->u.struct_field.access, VATR_ACCESS_PRIVATE);
    check_type_ident(f0->u.struct_field.type, "u64");
    check_type_ident(f1->u.struct_field.type, "u32");
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_struct_layout_align_only(void) {
    PCtx c = parse_str("struct S layout(align=128) { u8 x; }");
    VatrNode *s = item(&c, 0);
    CHECK_EQ(s->u.strukt.layout.has_align, 1);
    CHECK_EQ(s->u.strukt.layout.align, 128);
    CHECK_EQ(s->u.strukt.layout.has_pack, 0);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_struct_layout_pack_only(void) {
    PCtx c = parse_str("struct S layout(pack=2) { u16 x; }");
    VatrNode *s = item(&c, 0);
    CHECK_EQ(s->u.strukt.layout.has_align, 0);
    CHECK_EQ(s->u.strukt.layout.has_pack, 1);
    CHECK_EQ(s->u.strukt.layout.pack, 2);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_struct_array_field(void) {
    PCtx c = parse_str("struct S { [u64; 8] data; }");
    VatrNode *s = item(&c, 0);
    VatrNode *f = s->u.strukt.fields.items[0];
    CHECK_EQ(f->u.struct_field.type->kind, VATR_NODE_TYPE_ARRAY);
    check_type_ident(f->u.struct_field.type->u.type_array.elem, "u64");
    CHECK(f->u.struct_field.type->u.type_array.size->kind == VATR_NODE_INT_LIT);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_struct_cache_line_pad(void) {
    PCtx c = parse_str("struct S { u64 a; cache_line_pad 64; u64 b; }");
    VatrNode *s = item(&c, 0);
    CHECK_EQ(s->u.strukt.fields.count, 3);
    CHECK_EQ(s->u.strukt.fields.items[0]->kind, VATR_NODE_STRUCT_FIELD);
    CHECK_EQ(s->u.strukt.fields.items[1]->kind, VATR_NODE_CACHE_PAD);
    CHECK_EQ(s->u.strukt.fields.items[1]->u.cache_pad.bytes, 64);
    CHECK_EQ(s->u.strukt.fields.items[2]->kind, VATR_NODE_STRUCT_FIELD);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_var_type_init(void) {
    PCtx c = parse_str("void f() { u64 x = 1; }");
    VatrNode *f = item(&c, 0);
    VatrNode *l = stmt(f->u.func.body, 0);
    CHECK_EQ(l->kind, VATR_NODE_LET);
    check_lexeme(&l->u.let.name, "x");
    CHECK_EQ(l->u.let.is_const, 0);
    check_type_ident(l->u.let.type, "u64");
    CHECK(l->u.let.init && l->u.let.init->kind == VATR_NODE_INT_LIT);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_var_infer(void) {
    PCtx c = parse_str("void f() { var b = 20; }");
    VatrNode *f = item(&c, 0);
    VatrNode *l = stmt(f->u.func.body, 0);
    CHECK_EQ(l->kind, VATR_NODE_LET);
    CHECK_EQ(l->u.let.is_const, 0);
    CHECK(l->u.let.type == NULL);
    CHECK(l->u.let.init && l->u.let.init->kind == VATR_NODE_INT_LIT);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_const_decl(void) {
    PCtx c = parse_str("void f() { const float PI = 3.14; }");
    VatrNode *f = item(&c, 0);
    VatrNode *l = stmt(f->u.func.body, 0);
    CHECK_EQ(l->kind, VATR_NODE_LET);
    CHECK_EQ(l->u.let.is_const, 1);
    check_type_ident(l->u.let.type, "float");
    CHECK(l->u.let.init && l->u.let.init->kind == VATR_NODE_FLOAT_LIT);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_const_var(void) {
    PCtx c = parse_str("void f() { const var x = 5; }");
    VatrNode *f = item(&c, 0);
    VatrNode *l = stmt(f->u.func.body, 0);
    CHECK_EQ(l->kind, VATR_NODE_LET);
    CHECK_EQ(l->u.let.is_const, 1);
    CHECK(l->u.let.type == NULL);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_if_else(void) {
    PCtx c = parse_str("void f() { if (x) { } else { } }");
    VatrNode *f = item(&c, 0);
    VatrNode *n = stmt(f->u.func.body, 0);
    CHECK_EQ(n->kind, VATR_NODE_IF);
    CHECK(n->u.if_stmt.cond && n->u.if_stmt.cond->kind == VATR_NODE_IDENT);
    CHECK(n->u.if_stmt.then_body && n->u.if_stmt.then_body->kind == VATR_NODE_BLOCK);
    CHECK(n->u.if_stmt.else_body && n->u.if_stmt.else_body->kind == VATR_NODE_BLOCK);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_if_no_else(void) {
    PCtx c = parse_str("void f() { if (x) { } }");
    VatrNode *f = item(&c, 0);
    VatrNode *n = stmt(f->u.func.body, 0);
    CHECK_EQ(n->kind, VATR_NODE_IF);
    CHECK(n->u.if_stmt.else_body == NULL);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_if_else_if(void) {
    PCtx c = parse_str("void f() { if (a) { } else if (b) { } else { } }");
    VatrNode *f = item(&c, 0);
    VatrNode *n = stmt(f->u.func.body, 0);
    CHECK_EQ(n->kind, VATR_NODE_IF);
    CHECK(n->u.if_stmt.else_body && n->u.if_stmt.else_body->kind == VATR_NODE_IF);
    CHECK(n->u.if_stmt.else_body->u.if_stmt.else_body &&
          n->u.if_stmt.else_body->u.if_stmt.else_body->kind == VATR_NODE_BLOCK);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_while(void) {
    PCtx c = parse_str("void f() { while (x < 10) { } }");
    VatrNode *f = item(&c, 0);
    VatrNode *n = stmt(f->u.func.body, 0);
    CHECK_EQ(n->kind, VATR_NODE_WHILE);
    CHECK_EQ(n->u.while_stmt.cond->kind, VATR_NODE_BINARY);
    CHECK_EQ(n->u.while_stmt.cond->u.binary.op, VATR_TOK_LT);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_for(void) {
    PCtx c = parse_str("void f() { for (int i = 0; i < 10; i = i + 1) { } }");
    VatrNode *f = item(&c, 0);
    VatrNode *n = stmt(f->u.func.body, 0);
    CHECK_EQ(n->kind, VATR_NODE_FOR);
    CHECK(n->u.for_stmt.init && n->u.for_stmt.init->kind == VATR_NODE_LET);
    CHECK(n->u.for_stmt.cond && n->u.for_stmt.cond->kind == VATR_NODE_BINARY);
    CHECK_EQ(n->u.for_stmt.cond->u.binary.op, VATR_TOK_LT);
    CHECK(n->u.for_stmt.step && n->u.for_stmt.step->kind == VATR_NODE_BINARY);
    CHECK_EQ(n->u.for_stmt.step->u.binary.op, VATR_TOK_ASSIGN);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_return_value(void) {
    PCtx c = parse_str("int f() { return 42; }");
    VatrNode *f = item(&c, 0);
    VatrNode *n = stmt(f->u.func.body, 0);
    CHECK_EQ(n->kind, VATR_NODE_RETURN);
    CHECK(n->u.ret.value && n->u.ret.value->kind == VATR_NODE_INT_LIT);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_return_bare(void) {
    PCtx c = parse_str("void f() { return; }");
    VatrNode *f = item(&c, 0);
    VatrNode *n = stmt(f->u.func.body, 0);
    CHECK_EQ(n->kind, VATR_NODE_RETURN);
    CHECK(n->u.ret.value == NULL);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_parallel_for(void) {
    PCtx c = parse_str("void f() { parallel_for i in 0..n { } }");
    VatrNode *f = item(&c, 0);
    VatrNode *n = stmt(f->u.func.body, 0);
    CHECK_EQ(n->kind, VATR_NODE_PARALLEL_FOR);
    check_lexeme(&n->u.parallel_for.var, "i");
    CHECK(n->u.parallel_for.start && n->u.parallel_for.start->kind == VATR_NODE_INT_LIT);
    CHECK(n->u.parallel_for.end && n->u.parallel_for.end->kind == VATR_NODE_IDENT);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_binary_precedence(void) {
    PCtx c = parse_str("void f() { int x = a + b * c; }");
    VatrNode *f = item(&c, 0);
    VatrNode *l = stmt(f->u.func.body, 0);
    VatrNode *add = l->u.let.init;
    CHECK_EQ(add->kind, VATR_NODE_BINARY);
    CHECK_EQ(add->u.binary.op, VATR_TOK_PLUS);
    CHECK_EQ(add->u.binary.rhs->kind, VATR_NODE_BINARY);
    CHECK_EQ(add->u.binary.rhs->u.binary.op, VATR_TOK_STAR);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_assign_right_assoc(void) {
    PCtx c = parse_str("void f() { int x = a = b = c; }");
    VatrNode *f = item(&c, 0);
    VatrNode *l = stmt(f->u.func.body, 0);
    VatrNode *a1 = l->u.let.init;
    CHECK_EQ(a1->u.binary.op, VATR_TOK_ASSIGN);
    CHECK_EQ(a1->u.binary.rhs->u.binary.op, VATR_TOK_ASSIGN);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_unary(void) {
    PCtx c = parse_str("void f() { int x = !a; int y = -b; int z = ~c; }");
    VatrNode *f = item(&c, 0);
    VatrNode *l1 = stmt(f->u.func.body, 0);
    VatrNode *l2 = stmt(f->u.func.body, 1);
    VatrNode *l3 = stmt(f->u.func.body, 2);
    CHECK_EQ(l1->u.let.init->u.unary.op, VATR_TOK_BANG);
    CHECK_EQ(l2->u.let.init->u.unary.op, VATR_TOK_MINUS);
    CHECK_EQ(l3->u.let.init->u.unary.op, VATR_TOK_TILDE);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_call(void) {
    PCtx c = parse_str("void f() { g(1, 2); }");
    VatrNode *f = item(&c, 0);
    VatrNode *n = stmt(f->u.func.body, 0);
    CHECK_EQ(n->kind, VATR_NODE_EXPR_STMT);
    VatrNode *call = n->u.expr_stmt.expr;
    CHECK_EQ(call->kind, VATR_NODE_CALL);
    CHECK_EQ(call->u.call.callee->kind, VATR_NODE_IDENT);
    CHECK_EQ(call->u.call.args.count, 2);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_field_access(void) {
    PCtx c = parse_str("void f() { a.b.c; p->d; }");
    VatrNode *f = item(&c, 0);
    VatrNode *n1 = stmt(f->u.func.body, 0);
    VatrNode *n2 = stmt(f->u.func.body, 1);
    VatrNode *fc1 = n1->u.expr_stmt.expr;
    VatrNode *fc2 = n2->u.expr_stmt.expr;
    CHECK_EQ(fc1->kind, VATR_NODE_FIELD);
    CHECK_EQ(fc1->u.field.via_arrow, 0);
    CHECK_EQ(fc1->u.field.base->kind, VATR_NODE_FIELD); /* a.b */
    CHECK_EQ(fc2->kind, VATR_NODE_FIELD);
    CHECK_EQ(fc2->u.field.via_arrow, 1);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_index(void) {
    PCtx c = parse_str("void f() { a[i]; }");
    VatrNode *f = item(&c, 0);
    VatrNode *n = stmt(f->u.func.body, 0);
    VatrNode *idx = n->u.expr_stmt.expr;
    CHECK_EQ(idx->kind, VATR_NODE_INDEX);
    CHECK_EQ(idx->u.index.base->kind, VATR_NODE_IDENT);
    CHECK_EQ(idx->u.index.index->kind, VATR_NODE_IDENT);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_spawn_sync(void) {
    PCtx c = parse_str("void f() { i64 h = spawn worker(); sync h; }");
    VatrNode *f = item(&c, 0);
    VatrNode *n1 = stmt(f->u.func.body, 0);
    VatrNode *n2 = stmt(f->u.func.body, 1);
    VatrNode *sp = n1->u.let.init;
    VatrNode *sy = n2->u.expr_stmt.expr;
    CHECK_EQ(sp->kind, VATR_NODE_SPAWN);
    CHECK_EQ(sp->u.spawn.call->kind, VATR_NODE_CALL);
    CHECK_EQ(sy->kind, VATR_NODE_SYNC);
    CHECK_EQ(sy->u.sync.handle->kind, VATR_NODE_IDENT);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_sync_missing_operand(void) {
    PCtx c = parse_str("void f() { sync; }");
    CHECK(c.par.error_count > 0);
    pctx_free(&c);
}

static void test_bitwise_precedence(void) {
    PCtx c = parse_str("void f() { int x = a & b | c ^ d; }");
    VatrNode *f = item(&c, 0);
    VatrNode *l = stmt(f->u.func.body, 0);
    VatrNode *top = l->u.let.init;
    CHECK_EQ(top->u.binary.op, VATR_TOK_PIPE);        /* lowest of the three */
    CHECK_EQ(top->u.binary.lhs->u.binary.op, VATR_TOK_AMP);
    CHECK_EQ(top->u.binary.rhs->u.binary.op, VATR_TOK_CARET);
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_shift_precedence(void) {
    PCtx c = parse_str("void f() { int x = a << 2 + 1; }");
    VatrNode *f = item(&c, 0);
    VatrNode *l = stmt(f->u.func.body, 0);
    VatrNode *top = l->u.let.init;
    CHECK_EQ(top->u.binary.op, VATR_TOK_SHL);
    CHECK_EQ(top->u.binary.rhs->u.binary.op, VATR_TOK_PLUS); /* a << (2+1) */
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

static void test_struct_local_disambiguation(void) {
    /* `Point p;` must parse as a declaration (Point is a known struct type). */
    PCtx c = parse_str(
        "struct Point { int x; }\n"
        "void f() { Point p; var q = 1; }");
    VatrNode *f = item(&c, 1);
    VatrNode *l = stmt(f->u.func.body, 0);
    CHECK_EQ(l->kind, VATR_NODE_LET);
    check_type_ident(l->u.let.type, "Point");
    check_lexeme(&l->u.let.name, "p");
    CHECK_EQ(c.par.error_count, 0);
    pctx_free(&c);
}

/* --- error recovery ---------------------------------------------------- */

static void test_err_missing_semicolon(void) {
    PCtx c = parse_str("void f() { int x = 1 int y = 2; }");
    CHECK(c.par.error_count >= 1);
    CHECK_EQ(c.par.errors[0].kind, VATR_ERR_PARSE);
    CHECK(c.par.errors[0].line >= 1);
    CHECK(c.par.errors[0].col >= 1);
    VatrNode *f = item(&c, 0);
    CHECK_EQ(f->u.func.body->u.block.stmts.count, 1);
    pctx_free(&c);
}

static void test_err_missing_ident(void) {
    PCtx c = parse_str("void f() { int = 5; }");
    CHECK(c.par.error_count >= 1);
    VatrNode *f = item(&c, 0);
    CHECK(f && f->kind == VATR_NODE_FUNC);
    pctx_free(&c);
}

static void test_err_unclosed_block(void) {
    PCtx c = parse_str("void f() { int x = 1;");
    CHECK(c.par.error_count >= 1);
    VatrNode *f = item(&c, 0);
    CHECK(f && f->kind == VATR_NODE_FUNC);
    pctx_free(&c);
}

static void test_err_bad_expr(void) {
    PCtx c = parse_str("void f() { int x = ; }");
    CHECK(c.par.error_count >= 1);
    pctx_free(&c);
}

static void test_err_missing_rparen(void) {
    PCtx c = parse_str("void f(u64 n { }");
    CHECK(c.par.error_count >= 1);
    pctx_free(&c);
}

static void test_err_if_missing_paren(void) {
    PCtx c = parse_str("void f() { if x { } }");
    CHECK(c.par.error_count >= 1);
    pctx_free(&c);
}

static void test_err_struct_missing_semi(void) {
    PCtx c = parse_str("struct S { u64 a u64 b; }");
    CHECK(c.par.error_count >= 1);
    VatrNode *s = item(&c, 0);
    CHECK(s && s->kind == VATR_NODE_STRUCT);
    pctx_free(&c);
}

/* --- runner ------------------------------------------------------------ */

typedef void (*TestFn)(void);

int main(void) {
    TestFn tests[] = {
        test_empty_program,
        test_func_no_params,
        test_func_public_ret,
        test_func_private,
        test_func_params_types,
        test_kernel,
        test_kernel_access,
        test_postfix_ptr_func_param,
        test_struct_layout_full,
        test_struct_layout_align_only,
        test_struct_layout_pack_only,
        test_struct_array_field,
        test_struct_cache_line_pad,
        test_var_type_init,
        test_var_infer,
        test_const_decl,
        test_const_var,
        test_if_else,
        test_if_no_else,
        test_if_else_if,
        test_while,
        test_for,
        test_return_value,
        test_return_bare,
        test_parallel_for,
        test_binary_precedence,
        test_assign_right_assoc,
        test_unary,
        test_call,
        test_field_access,
        test_index,
        test_spawn_sync,
        test_sync_missing_operand,
        test_bitwise_precedence,
        test_shift_precedence,
        test_struct_local_disambiguation,
        test_err_missing_semicolon,
        test_err_missing_ident,
        test_err_unclosed_block,
        test_err_bad_expr,
        test_err_missing_rparen,
        test_err_if_missing_paren,
        test_err_struct_missing_semi,
    };
    size_t n = sizeof(tests) / sizeof(tests[0]);
    for (size_t i = 0; i < n; ++i) {
        tests[i]();
    }
    if (g_failures == 0) {
        printf("OK: %zu tests, %zu checks passed\n", n, (size_t)g_checks);
        return 0;
    }
    printf("FAILED: %zu failures out of %zu checks\n",
           (size_t)g_failures, (size_t)g_checks);
    return 1;
}
