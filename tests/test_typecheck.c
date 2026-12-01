#include "vatr_arena.h"
#include "vatr_ast.h"
#include "vatr_lexer.h"
#include "vatr_parser.h"
#include "vatr_type.h"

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
    VatrTypeResult tr;
} TCtx;

static TCtx run(const char *src) {
    TCtx c;
    c.arena = vatr_arena_create(0);
    VatrLexResult lex = vatr_lex(src, strlen(src), c.arena);
    VatrParseResult par = vatr_parse(lex.tokens, lex.token_count, c.arena);
    c.tr = vatr_typecheck(par.program, c.arena, NULL);
    return c;
}

/* Same as run() but with the --relax-types widening flag enabled. */
static TCtx run_relax(const char *src) {
    TCtx c;
    c.arena = vatr_arena_create(0);
    VatrLexResult lex = vatr_lex(src, strlen(src), c.arena);
    VatrParseResult par = vatr_parse(lex.tokens, lex.token_count, c.arena);
    VatrTypeOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.relax_types = 1;
    c.tr = vatr_typecheck(par.program, c.arena, &opts);
    return c;
}

static void free_t(TCtx *c) { vatr_arena_destroy(c->arena); }

static const VatrStructDef *struct_at(const TCtx *c, size_t i) {
    return c->tr.structs[i];
}

static const VatrFieldInfo *field_of(const VatrStructDef *d, size_t i) {
    return &d->fields[i];
}

/* --- basic type checking ---------------------------------------------- */

static void test_var_infer(void) {
    TCtx c = run("void f() { var x = 5; var y = true; }");
    CHECK_EQ(c.tr.error_count, 0);
    CHECK_EQ(c.tr.warning_count, 0);
    free_t(&c);
}

static void test_var_annotation_ok(void) {
    TCtx c = run("void f() { u64 x = 5; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_var_annotation_mismatch(void) {
    TCtx c = run("void f() { bool x = 5; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_const_immutable(void) {
    TCtx c = run("void f() { const var x = 5; x = 6; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_var_mutable_assign(void) {
    TCtx c = run("void f() { var x = 5; x = 6; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_int_float_aliases(void) {
    TCtx c = run("void f() { int x = 1; float y = 2.0; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_call_arg_count(void) {
    TCtx c = run("void g(u64 a) {} void f() { g(1, 2); }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_call_arg_type(void) {
    TCtx c = run("void g(u64 a) {} void f() { g(true); }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_arithmetic_bool(void) {
    TCtx c = run("void f() { var x = true + false; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_unary_bang_nonbool(void) {
    TCtx c = run("void f() { var x = !5; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_return_match_ok(void) {
    TCtx c = run("u64 f() { return 5; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_return_literal_promotion(void) {
    /* unsuffixed int literal is promoted to the return type */
    TCtx c = run("u64 f() { return 1; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_return_mismatch(void) {
    TCtx c = run("u64 f() { return true; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_return_value_from_void(void) {
    TCtx c = run("void f() { return 5; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_binary_literal_promotion(void) {
    /* `u64 + 1` promotes the int literal; no error */
    TCtx c = run("u64 f(u64 a) { return a + 1; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_binary_type_mismatch(void) {
    TCtx c = run("void f() { var x = true + 1; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_float_literal_to_f32(void) {
    TCtx c = run("f32 f() { return 1.5; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_field_access_ok(void) {
    TCtx c = run("struct S { u64 a; bool b; }"
                 "void f(S s) { var x = s.a; var y = s.b; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_pointer_field_access_ok(void) {
    TCtx c = run("struct S { u64 a; } void f(*S p) { var x = p->a; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_field_unknown(void) {
    TCtx c = run("struct S { u64 a; } void f(S s) { var x = s.zz; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_index_ptr(void) {
    TCtx c = run("void f(*u64 p, u64 i) { var x = p[i]; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_if_cond_not_bool(void) {
    TCtx c = run("void f() { if (5) { } }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_if_cond_bool_ok(void) {
    TCtx c = run("void f() { if (true) { var x = 1; } }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_while_cond_ok(void) {
    TCtx c = run("void f() { var i = 0; while (i < 10) { i = i + 1; } }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

/* --- layout validation ------------------------------------------------ */

static void test_layout_align_ok(void) {
    TCtx c = run("struct S layout(align=64) { u64 a; u64 b; }");
    CHECK_EQ(c.tr.error_count, 0);
    CHECK_EQ(c.tr.warning_count, 0);
    const VatrStructDef *d = struct_at(&c, 0);
    CHECK_EQ(d->size, 64);
    CHECK_EQ(d->align, 64);
    CHECK_EQ(field_of(d, 0)->offset, 0);
    CHECK_EQ(field_of(d, 1)->offset, 8);
    free_t(&c);
}

static void test_layout_pack_ok(void) {
    TCtx c = run("struct S layout(pack=1) { u64 a; u8 b; }");
    CHECK_EQ(c.tr.error_count, 0);
    const VatrStructDef *d = struct_at(&c, 0);
    CHECK_EQ(d->size, 9);
    CHECK_EQ(d->align, 1);
    CHECK_EQ(field_of(d, 0)->offset, 0);
    CHECK_EQ(field_of(d, 1)->offset, 8);
    free_t(&c);
}

static void test_layout_align_pack_ok(void) {
    TCtx c = run("struct S layout(align=32, pack=4) { u64 a; u8 b; }");
    CHECK_EQ(c.tr.error_count, 0);
    const VatrStructDef *d = struct_at(&c, 0);
    CHECK_EQ(d->size, 32);
    CHECK_EQ(d->align, 32);
    CHECK_EQ(field_of(d, 0)->offset, 0);
    CHECK_EQ(field_of(d, 1)->offset, 8);
    free_t(&c);
}

static void test_align_not_pow2(void) {
    TCtx c = run("struct S layout(align=3) { u64 a; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_align_too_large(void) {
    TCtx c = run("struct S layout(align=8192) { u64 a; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_pack_invalid(void) {
    TCtx c = run("struct S layout(pack=32) { u64 a; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_align_lt_pack(void) {
    TCtx c = run("struct S layout(align=2, pack=8) { u64 a; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

static void test_align_lt_field_align(void) {
    TCtx c = run("struct S layout(align=2) { u64 a; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

/* --- cache_line_pad --------------------------------------------------- */

static void test_cache_pad_size(void) {
    TCtx c = run("struct S { u64 a; cache_line_pad 56; u64 b; }");
    CHECK_EQ(c.tr.error_count, 0);
    CHECK_EQ(c.tr.warning_count, 0); /* b preceded by pad */
    const VatrStructDef *d = struct_at(&c, 0);
    CHECK_EQ(d->size, 72);
    CHECK_EQ(d->align, 8);
    CHECK_EQ(field_of(d, 0)->offset, 0);
    CHECK_EQ(field_of(d, 1)->offset, 64);
    free_t(&c);
}

static void test_cache_pad_align_change(void) {
    TCtx c = run("struct S layout(align=64) { u64 a; cache_line_pad 8; u64 b; }");
    CHECK_EQ(c.tr.error_count, 0);
    const VatrStructDef *d = struct_at(&c, 0);
    CHECK_EQ(d->size, 64);
    CHECK_EQ(d->align, 64);
    CHECK_EQ(field_of(d, 1)->offset, 16);
    free_t(&c);
}

static void test_cache_line_warning(void) {
    TCtx c = run("struct S { u64 a0; u64 a1; u64 a2; u64 a3; u64 a4;"
                 " u64 a5; u64 a6; [u64; 2] arr; }");
    CHECK_EQ(c.tr.error_count, 0);
    CHECK_EQ(c.tr.warning_count, 1);
    free_t(&c);
}

static void test_cache_line_suppressed_by_pad(void) {
    TCtx c = run("struct S { u64 a; cache_line_pad 48; [u64; 2] arr; }");
    CHECK_EQ(c.tr.error_count, 0);
    CHECK_EQ(c.tr.warning_count, 0); /* crossing field preceded by pad */
    const VatrStructDef *d = struct_at(&c, 0);
    CHECK_EQ(d->size, 72);
    CHECK_EQ(field_of(d, 1)->offset, 56);
    free_t(&c);
}

/* --- layout intrinsics ------------------------------------------------ */

static void test_sizeof_intrinsic(void) {
    /* struct name is encoded in the intrinsic name; zero args, returns i64 */
    TCtx c = run("struct S { u64 a; } i64 f() { return __vatr_llvm_sizeof_S(); }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_offsetof_intrinsic(void) {
    TCtx c = run("struct S { u64 a; u8 b; }"
                 "i64 f() { return __vatr_llvm_offsetof_S_b(); }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_intrinsic_takes_no_args(void) {
    TCtx c = run("struct S { u64 a; }"
                 "i64 f() { return __vatr_llvm_sizeof_S(1); }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}

/* --- driver ------------------------------------------------------------ */

/* ---- --relax-types implicit widening (task A) ------------------------ */

static void test_relax_widen_assign_ok(void) {
    TCtx c = run_relax("i32 f() { i32 x = 5; u64 y = x; return 0; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}
static void test_relax_widen_return_ok(void) {
    TCtx c = run_relax("u64 f() { i32 x = 5; return x; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}
static void test_relax_widen_call_arg_ok(void) {
    TCtx c = run_relax("void g(u64 a) {} i32 f() { i32 x = 5; g(x); return 0; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}
static void test_relax_widen_float_ok(void) {
    TCtx c = run_relax("f64 f() { f32 x = 1.5; return x; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}
static void test_strict_widen_assign_error(void) {
    TCtx c = run("i32 f() { i32 x = 5; u64 y = x; return 0; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}
static void test_strict_widen_return_error(void) {
    TCtx c = run("u64 f() { i32 x = 5; return x; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}
static void test_narrow_error_strict(void) {
    TCtx c = run("u64 f() { u64 x = 1; i32 y = x; return 0; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}
static void test_narrow_error_relax(void) {
    TCtx c = run_relax("u64 f() { u64 x = 1; i32 y = x; return 0; }");
    CHECK_EQ(c.tr.error_count, 1);
    free_t(&c);
}
static void test_literal_still_ok_strict(void) {
    /* literal context derivation is independent of --relax-types */
    TCtx c = run("u64 f() { u64 x = 0; return 1; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

/* --- task B: spawn / sync / parallel_for ------------------------------ */

static void test_spawn_returns_handle(void) {
    TCtx c = run("i64 work(i64 x) { return x; } "
                 "i32 f() { i64 h = spawn work(1); sync h; return 0; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_spawn_type_mismatch(void) {
    /* spawning a non-function / wrong arity is rejected */
    TCtx c = run("i64 work(i64 x) { return x; } "
                 "i32 f() { i64 h = spawn work(1, 2); return 0; }");
    CHECK(c.tr.error_count > 0);
    free_t(&c);
}

static void test_sync_nonint_handle(void) {
    TCtx c = run("i32 f() { f32 x = 1.5; sync x; return 0; }");
    CHECK(c.tr.error_count > 0);
    free_t(&c);
}

static void test_parallel_for_ok(void) {
    TCtx c = run("i32 f() { i64 t = 0; parallel_for k in 0..100 { t = t + k; } "
                 "return 0; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_parallel_for_float_range(void) {
    TCtx c = run("i32 f() { parallel_for k in 0.0..1.0 { } return 0; }");
    CHECK(c.tr.error_count > 0);
    free_t(&c);
}

static void test_parallel_for_var_i64(void) {
    /* a literal-bound range gives the loop variable i64 so it can accumulate
     * into an i64 scalar without --relax-types */
    TCtx c = run("i64 f() { i64 t = 0; parallel_for k in 0..100 { t = t + k; } "
                 "return t; }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

static void test_parallel_for_capture_ptr(void) {
    TCtx c = run("void f(*i64 a, i64 n) { parallel_for k in 0..n { a[k] = k; } }");
    CHECK_EQ(c.tr.error_count, 0);
    free_t(&c);
}

int main(void) {
    struct { const char *name; void (*fn)(void); } tests[] = {
        {"var_infer", test_var_infer},
        {"var_annotation_ok", test_var_annotation_ok},
        {"var_annotation_mismatch", test_var_annotation_mismatch},
        {"const_immutable", test_const_immutable},
        {"var_mutable_assign", test_var_mutable_assign},
        {"int_float_aliases", test_int_float_aliases},
        {"call_arg_count", test_call_arg_count},
        {"call_arg_type", test_call_arg_type},
        {"arithmetic_bool", test_arithmetic_bool},
        {"unary_bang_nonbool", test_unary_bang_nonbool},
        {"return_match_ok", test_return_match_ok},
        {"return_literal_promotion", test_return_literal_promotion},
        {"return_mismatch", test_return_mismatch},
        {"return_value_from_void", test_return_value_from_void},
        {"binary_literal_promotion", test_binary_literal_promotion},
        {"binary_type_mismatch", test_binary_type_mismatch},
        {"float_literal_to_f32", test_float_literal_to_f32},
        {"field_access_ok", test_field_access_ok},
        {"pointer_field_access_ok", test_pointer_field_access_ok},
        {"field_unknown", test_field_unknown},
        {"index_ptr", test_index_ptr},
        {"if_cond_not_bool", test_if_cond_not_bool},
        {"if_cond_bool_ok", test_if_cond_bool_ok},
        {"while_cond_ok", test_while_cond_ok},
        {"relax_widen_assign_ok", test_relax_widen_assign_ok},
        {"relax_widen_return_ok", test_relax_widen_return_ok},
        {"relax_widen_call_arg_ok", test_relax_widen_call_arg_ok},
        {"relax_widen_float_ok", test_relax_widen_float_ok},
        {"strict_widen_assign_error", test_strict_widen_assign_error},
        {"strict_widen_return_error", test_strict_widen_return_error},
        {"narrow_error_strict", test_narrow_error_strict},
        {"narrow_error_relax", test_narrow_error_relax},
        {"literal_still_ok_strict", test_literal_still_ok_strict},
        {"layout_align_ok", test_layout_align_ok},
        {"layout_pack_ok", test_layout_pack_ok},
        {"layout_align_pack_ok", test_layout_align_pack_ok},
        {"align_not_pow2", test_align_not_pow2},
        {"align_too_large", test_align_too_large},
        {"pack_invalid", test_pack_invalid},
        {"align_lt_pack", test_align_lt_pack},
        {"align_lt_field_align", test_align_lt_field_align},
        {"cache_pad_size", test_cache_pad_size},
        {"cache_pad_align_change", test_cache_pad_align_change},
        {"cache_line_warning", test_cache_line_warning},
        {"cache_line_suppressed_by_pad", test_cache_line_suppressed_by_pad},
        {"sizeof_intrinsic", test_sizeof_intrinsic},
        {"offsetof_intrinsic", test_offsetof_intrinsic},
        {"intrinsic_takes_no_args", test_intrinsic_takes_no_args},
        {"spawn_returns_handle", test_spawn_returns_handle},
        {"spawn_type_mismatch", test_spawn_type_mismatch},
        {"sync_nonint_handle", test_sync_nonint_handle},
        {"parallel_for_ok", test_parallel_for_ok},
        {"parallel_for_float_range", test_parallel_for_float_range},
        {"parallel_for_var_i64", test_parallel_for_var_i64},
        {"parallel_for_capture_ptr", test_parallel_for_capture_ptr},
    };
    size_t n = sizeof(tests) / sizeof(tests[0]);
    for (size_t i = 0; i < n; i++) {
        tests[i].fn();
    }
    if (g_failures == 0) {
        printf("OK: %zu tests, %d checks passed\n", n, g_checks);
        return 0;
    }
    printf("FAILED: %d failures out of %d checks\n", g_failures, g_checks);
    return 1;
}
