#include "vatr_arena.h"
#include "vatr_lexer.h"
#include "vatr_token.h"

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
    VatrLexResult res;
} Ctx;

/* Lex a string literal (static storage outlives the arena). */
static Ctx lex_str(const char *src, int skip_comments) {
    Ctx c;
    c.arena = vatr_arena_create(0);
    c.res = vatr_lex_with_options(src, strlen(src), c.arena, skip_comments);
    return c;
}

static void ctx_free(Ctx *c) {
    vatr_arena_destroy(c->arena);
}

static const VatrToken *tk(const Ctx *c, size_t i) {
    return &c->res.tokens[i];
}

static void expect_kind(const Ctx *c, size_t i, VatrTokenKind k) {
    if (i >= c->res.token_count) {
        fprintf(stderr, "FAIL: token %zu missing (count=%zu)\n",
                i, c->res.token_count);
        g_failures++;
        return;
    }
    CHECK_EQ(tk(c, i)->kind, k);
}

static void expect_lexeme(const Ctx *c, size_t i, const char *s) {
    const VatrToken *t = tk(c, i);
    if (t->length != strlen(s) || memcmp(t->start, s, t->length) != 0) {
        fprintf(stderr, "FAIL: token %zu lexeme != '%s'\n", i, s);
        g_failures++;
    }
}

/* --- tests ------------------------------------------------------------ */

static void test_empty_input(void) {
    Ctx c = lex_str("", 1);
    CHECK_EQ(c.res.token_count, 1);
    expect_kind(&c, 0, VATR_TOK_EOF);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_identifiers(void) {
    Ctx c = lex_str("foo bar _x abc123", 1);
    CHECK_EQ(c.res.token_count, 5);
    expect_kind(&c, 0, VATR_TOK_IDENTIFIER);
    expect_kind(&c, 1, VATR_TOK_IDENTIFIER);
    expect_kind(&c, 2, VATR_TOK_IDENTIFIER);
    expect_kind(&c, 3, VATR_TOK_IDENTIFIER);
    expect_lexeme(&c, 0, "foo");
    expect_lexeme(&c, 2, "_x");
    expect_kind(&c, 4, VATR_TOK_EOF);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_keywords(void) {
    const char *src =
        "public private void var const int float struct layout align pack "
        "kernel parallel_for spawn sync return if else while for true false";
    Ctx c = lex_str(src, 1);
    VatrTokenKind kinds[] = {
        VATR_TOK_KW_PUBLIC, VATR_TOK_KW_PRIVATE, VATR_TOK_KW_VOID,
        VATR_TOK_KW_VAR, VATR_TOK_KW_CONST, VATR_TOK_KW_INT, VATR_TOK_KW_FLOAT,
        VATR_TOK_KW_STRUCT, VATR_TOK_KW_LAYOUT, VATR_TOK_KW_ALIGN,
        VATR_TOK_KW_PACK, VATR_TOK_KW_KERNEL, VATR_TOK_KW_PARALLEL_FOR,
        VATR_TOK_KW_SPAWN, VATR_TOK_KW_SYNC, VATR_TOK_KW_RETURN,
        VATR_TOK_KW_IF, VATR_TOK_KW_ELSE, VATR_TOK_KW_WHILE, VATR_TOK_KW_FOR,
        VATR_TOK_KW_TRUE, VATR_TOK_KW_FALSE,
    };
    CHECK_EQ(c.res.token_count, 23);
    for (size_t i = 0; i < 22; ++i) {
        expect_kind(&c, i, kinds[i]);
    }
    expect_kind(&c, 22, VATR_TOK_EOF);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_integers(void) {
    Ctx c = lex_str("42 0 123", 1);
    CHECK_EQ(c.res.token_count, 4);
    expect_kind(&c, 0, VATR_TOK_INTEGER);
    expect_kind(&c, 1, VATR_TOK_INTEGER);
    expect_kind(&c, 2, VATR_TOK_INTEGER);
    expect_lexeme(&c, 0, "42");
    ctx_free(&c);
}

static void test_hex_binary_octal(void) {
    Ctx c = lex_str("0xFF 0b1010 0o17", 1);
    CHECK_EQ(c.res.token_count, 4);
    expect_kind(&c, 0, VATR_TOK_INTEGER);
    expect_lexeme(&c, 0, "0xFF");
    expect_lexeme(&c, 1, "0b1010");
    expect_lexeme(&c, 2, "0o17");
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_floats(void) {
    Ctx c = lex_str("3.14 1.5e3 2e-2 0.5", 1);
    CHECK_EQ(c.res.token_count, 5);
    expect_kind(&c, 0, VATR_TOK_FLOAT);
    expect_kind(&c, 1, VATR_TOK_FLOAT);
    expect_kind(&c, 2, VATR_TOK_FLOAT);
    expect_kind(&c, 3, VATR_TOK_FLOAT);
    expect_lexeme(&c, 2, "2e-2");
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_number_suffixes(void) {
    Ctx c = lex_str("42u32 3.14f64 100i64 2.0f32", 1);
    CHECK_EQ(c.res.token_count, 5);
    expect_kind(&c, 0, VATR_TOK_INTEGER);
    expect_lexeme(&c, 0, "42u32");
    expect_kind(&c, 1, VATR_TOK_FLOAT);
    expect_lexeme(&c, 1, "3.14f64");
    expect_kind(&c, 2, VATR_TOK_INTEGER);
    expect_lexeme(&c, 2, "100i64");
    expect_kind(&c, 3, VATR_TOK_FLOAT);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_bad_number_suffix(void) {
    Ctx c = lex_str("42zz", 1);
    CHECK_EQ(c.res.token_count, 2);
    expect_kind(&c, 0, VATR_TOK_INTEGER);
    expect_lexeme(&c, 0, "42zz");
    CHECK_EQ(c.res.error_count, 1);
    CHECK_EQ(c.res.errors[0].kind, VATR_ERR_LEX_BAD_NUMBER);
    ctx_free(&c);
}

static void test_strings(void) {
    Ctx c = lex_str("\"hello\" \"\"", 1);
    CHECK_EQ(c.res.token_count, 3);
    expect_kind(&c, 0, VATR_TOK_STRING);
    CHECK(strcmp(tk(&c, 0)->str_value, "hello") == 0);
    CHECK_EQ(tk(&c, 0)->str_length, 5);
    expect_kind(&c, 1, VATR_TOK_STRING);
    CHECK_EQ(tk(&c, 1)->str_length, 0);
    CHECK(strcmp(tk(&c, 1)->str_value, "") == 0);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_string_escapes(void) {
    /* vatr source: "a\nb\tc" -> decoded: a<NL>b<TAB>c */
    Ctx c = lex_str("\"a\\nb\\tc\"", 1);
    CHECK_EQ(c.res.token_count, 2);
    expect_kind(&c, 0, VATR_TOK_STRING);
    CHECK(strcmp(tk(&c, 0)->str_value, "a\nb\tc") == 0);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_string_backslash_quote(void) {
    /* vatr source: "\\" (two backslashes) -> one backslash */
    Ctx c = lex_str("\"\\\\\"", 1);
    expect_kind(&c, 0, VATR_TOK_STRING);
    CHECK(strcmp(tk(&c, 0)->str_value, "\\") == 0);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);

    /* vatr source: "\"" (backslash quote) -> one quote */
    Ctx c2 = lex_str("\"\\\"\"", 1);
    expect_kind(&c2, 0, VATR_TOK_STRING);
    CHECK(strcmp(tk(&c2, 0)->str_value, "\"") == 0);
    CHECK_EQ(c2.res.error_count, 0);
    ctx_free(&c2);
}

static void test_string_hex_escape(void) {
    Ctx c = lex_str("\"\\x41\\x42\"", 1);
    expect_kind(&c, 0, VATR_TOK_STRING);
    CHECK(strcmp(tk(&c, 0)->str_value, "AB") == 0);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_operators(void) {
    const char *src =
        "+ - * / % == != < > <= >= && || ! = -> :: . , ; : ( ) { } [ ]";
    Ctx c = lex_str(src, 1);
    VatrTokenKind kinds[] = {
        VATR_TOK_PLUS, VATR_TOK_MINUS, VATR_TOK_STAR, VATR_TOK_SLASH,
        VATR_TOK_PERCENT, VATR_TOK_EQEQ, VATR_TOK_NEQ, VATR_TOK_LT,
        VATR_TOK_GT, VATR_TOK_LE, VATR_TOK_GE, VATR_TOK_ANDAND,
        VATR_TOK_OROR, VATR_TOK_BANG, VATR_TOK_ASSIGN, VATR_TOK_ARROW,
        VATR_TOK_COLONCOLON, VATR_TOK_DOT, VATR_TOK_COMMA, VATR_TOK_SEMI,
        VATR_TOK_COLON, VATR_TOK_LPAREN, VATR_TOK_RPAREN, VATR_TOK_LBRACE,
        VATR_TOK_RBRACE, VATR_TOK_LBRACKET, VATR_TOK_RBRACKET,
    };
    CHECK_EQ(c.res.token_count, 28);
    for (size_t i = 0; i < 27; ++i) {
        expect_kind(&c, i, kinds[i]);
    }
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_bitwise_operators(void) {
    const char *src = "a & b | c ^ d ~ e << 2 >> 3";
    Ctx c = lex_str(src, 1);
    CHECK_EQ(c.res.token_count, 14);
    expect_kind(&c, 0, VATR_TOK_IDENTIFIER);
    expect_kind(&c, 1, VATR_TOK_AMP);
    expect_kind(&c, 2, VATR_TOK_IDENTIFIER);
    expect_kind(&c, 3, VATR_TOK_PIPE);
    expect_kind(&c, 4, VATR_TOK_IDENTIFIER);
    expect_kind(&c, 5, VATR_TOK_CARET);
    expect_kind(&c, 6, VATR_TOK_IDENTIFIER);
    expect_kind(&c, 7, VATR_TOK_TILDE);
    expect_kind(&c, 8, VATR_TOK_IDENTIFIER);
    expect_kind(&c, 9, VATR_TOK_SHL);
    expect_kind(&c, 10, VATR_TOK_INTEGER);
    expect_kind(&c, 11, VATR_TOK_SHR);
    expect_kind(&c, 12, VATR_TOK_INTEGER);
    expect_kind(&c, 13, VATR_TOK_EOF);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_shift_vs_relational(void) {
    Ctx c = lex_str("a<b a<<b a<=b a>>b a>=b", 1);
    CHECK_EQ(c.res.token_count, 16);
    expect_kind(&c, 1, VATR_TOK_LT);
    expect_kind(&c, 4, VATR_TOK_SHL);
    expect_kind(&c, 7, VATR_TOK_LE);
    expect_kind(&c, 10, VATR_TOK_SHR);
    expect_kind(&c, 13, VATR_TOK_GE);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_logical_vs_bitwise(void) {
    Ctx c = lex_str("a && b & c || d | e", 1);
    CHECK_EQ(c.res.token_count, 10);
    expect_kind(&c, 1, VATR_TOK_ANDAND);
    expect_kind(&c, 3, VATR_TOK_AMP);
    expect_kind(&c, 5, VATR_TOK_OROR);
    expect_kind(&c, 7, VATR_TOK_PIPE);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_slash_division(void) {
    Ctx c = lex_str("a/b", 1);
    CHECK_EQ(c.res.token_count, 4);
    expect_kind(&c, 0, VATR_TOK_IDENTIFIER);
    expect_kind(&c, 1, VATR_TOK_SLASH);
    expect_kind(&c, 2, VATR_TOK_IDENTIFIER);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_comments_skipped(void) {
    Ctx c = lex_str("// line comment\n42 /* block */ 7", 1);
    CHECK_EQ(c.res.token_count, 3);
    expect_kind(&c, 0, VATR_TOK_INTEGER);
    expect_lexeme(&c, 0, "42");
    expect_kind(&c, 1, VATR_TOK_INTEGER);
    expect_lexeme(&c, 1, "7");
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_nested_comments(void) {
    Ctx c = lex_str("/* a /* b */ c */ 1", 1);
    CHECK_EQ(c.res.token_count, 2);
    expect_kind(&c, 0, VATR_TOK_INTEGER);
    expect_lexeme(&c, 0, "1");
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_keep_comments_option(void) {
    Ctx c = lex_str("// a\n/* b */ 1", 0);
    CHECK_EQ(c.res.token_count, 4);
    expect_kind(&c, 0, VATR_TOK_LINE_COMMENT);
    expect_kind(&c, 1, VATR_TOK_BLOCK_COMMENT);
    expect_kind(&c, 2, VATR_TOK_INTEGER);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

static void test_unterminated_string(void) {
    Ctx c = lex_str("\"abc", 1);
    CHECK_EQ(c.res.error_count, 1);
    CHECK_EQ(c.res.errors[0].kind, VATR_ERR_LEX_UNTERMINATED_STRING);
    CHECK_EQ(c.res.errors[0].line, 1);
    ctx_free(&c);
}

static void test_unterminated_comment(void) {
    Ctx c = lex_str("/* abc", 1);
    CHECK_EQ(c.res.error_count, 1);
    CHECK_EQ(c.res.errors[0].kind, VATR_ERR_LEX_UNTERMINATED_COMMENT);
    ctx_free(&c);
}

static void test_illegal_char(void) {
    Ctx c = lex_str("a @ b", 1);
    CHECK_EQ(c.res.error_count, 1);
    CHECK_EQ(c.res.errors[0].kind, VATR_ERR_LEX_ILLEGAL_CHARACTER);
    CHECK_EQ(c.res.errors[0].col, 3);
    CHECK_EQ(c.res.token_count, 3);
    expect_kind(&c, 0, VATR_TOK_IDENTIFIER);
    expect_kind(&c, 1, VATR_TOK_IDENTIFIER);
    ctx_free(&c);
}

static void test_line_col_tracking(void) {
    Ctx c = lex_str("a\n  b", 1);
    CHECK_EQ(c.res.token_count, 3);
    CHECK_EQ(tk(&c, 0)->line, 1);
    CHECK_EQ(tk(&c, 0)->col, 1);
    CHECK_EQ(tk(&c, 1)->line, 2);
    CHECK_EQ(tk(&c, 1)->col, 3);
    ctx_free(&c);
}

static void test_whitespace_newlines(void) {
    Ctx c = lex_str("  \n\t  foo\n", 1);
    CHECK_EQ(c.res.token_count, 2);
    expect_kind(&c, 0, VATR_TOK_IDENTIFIER);
    expect_lexeme(&c, 0, "foo");
    CHECK_EQ(tk(&c, 0)->line, 2);
    CHECK_EQ(c.res.error_count, 0);
    ctx_free(&c);
}

/* --- runner ----------------------------------------------------------- */

typedef void (*TestFn)(void);

int main(void) {
    TestFn tests[] = {
        test_empty_input,
        test_identifiers,
        test_keywords,
        test_integers,
        test_hex_binary_octal,
        test_floats,
        test_number_suffixes,
        test_bad_number_suffix,
        test_strings,
        test_string_escapes,
        test_string_backslash_quote,
        test_string_hex_escape,
        test_operators,
        test_bitwise_operators,
        test_shift_vs_relational,
        test_logical_vs_bitwise,
        test_slash_division,
        test_comments_skipped,
        test_nested_comments,
        test_keep_comments_option,
        test_unterminated_string,
        test_unterminated_comment,
        test_illegal_char,
        test_line_col_tracking,
        test_whitespace_newlines,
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
