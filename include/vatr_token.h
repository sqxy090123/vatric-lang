#ifndef VATR_TOKEN_H
#define VATR_TOKEN_H

#include <stddef.h>
#include <stdint.h>

/*
 * VatrTokenKind -- complete lexical token vocabulary.
 *
 * Coverage note: LineComment and BlockComment kinds exist so the enum "covers"
 * comments, but the lexer skips them by default (see vatr_lex_with_options).
 *
 * Lifetime & ownership:
 *   - VatrToken.start points into the source buffer supplied to the lexer.
 *     The caller must keep the source alive as long as any token is used.
 *   - VatrToken.str_value (string literals only) points into the arena passed
 *     to the lexer; it is owned by that arena.
 */

typedef enum VatrTokenKind {
    VATR_TOK_EOF = 0,

    /* Literals */
    VATR_TOK_IDENTIFIER,
    VATR_TOK_INTEGER,
    VATR_TOK_FLOAT,
    VATR_TOK_STRING,
    VATR_TOK_CHAR,

    /* Keywords */
    VATR_TOK_KW_PUBLIC,
    VATR_TOK_KW_PRIVATE,
    VATR_TOK_KW_VOID,
    VATR_TOK_KW_VAR,
    VATR_TOK_KW_CONST,
    VATR_TOK_KW_INT,
    VATR_TOK_KW_FLOAT,
    VATR_TOK_KW_STRUCT,
    VATR_TOK_KW_LAYOUT,
    VATR_TOK_KW_ALIGN,
    VATR_TOK_KW_PACK,
    VATR_TOK_KW_KERNEL,
    VATR_TOK_KW_PARALLEL_FOR,
    VATR_TOK_KW_SPAWN,
    VATR_TOK_KW_SYNC,
    VATR_TOK_KW_RETURN,
    VATR_TOK_KW_IF,
    VATR_TOK_KW_ELSE,
    VATR_TOK_KW_WHILE,
    VATR_TOK_KW_FOR,
    VATR_TOK_KW_BREAK,
    VATR_TOK_KW_CONTINUE,
    VATR_TOK_KW_TRUE,
    VATR_TOK_KW_FALSE,
    VATR_TOK_KW_EXTERN,
    VATR_TOK_KW_ENUM,
    VATR_TOK_KW_MATCH,
    VATR_TOK_KW_USE,
    VATR_TOK_KW_AS,

    /* Operators / punctuation */
    VATR_TOK_PLUS,
    VATR_TOK_MINUS,
    VATR_TOK_STAR,
    VATR_TOK_SLASH,
    VATR_TOK_PERCENT,
    VATR_TOK_EQEQ,
    VATR_TOK_NEQ,
    VATR_TOK_LT,
    VATR_TOK_GT,
    VATR_TOK_LE,
    VATR_TOK_GE,
    VATR_TOK_ANDAND,
    VATR_TOK_OROR,
    VATR_TOK_BANG,
    VATR_TOK_AMP,    /* &   bitwise and */
    VATR_TOK_PIPE,   /* |   bitwise or  */
    VATR_TOK_CARET,  /* ^   bitwise xor */
    VATR_TOK_TILDE,  /* ~   bitwise not */
    VATR_TOK_SHL,    /* <<  left shift  */
    VATR_TOK_SHR,    /* >>  right shift */
    VATR_TOK_ASSIGN,
    VATR_TOK_ARROW,
    VATR_TOK_FATARROW, /* =>  match arm separator */
    VATR_TOK_COLONCOLON,
    VATR_TOK_DOT,
    VATR_TOK_DOTDOT, /* .. inclusive range */
    VATR_TOK_COMMA,
    VATR_TOK_SEMI,
    VATR_TOK_COLON,
    VATR_TOK_LPAREN,
    VATR_TOK_RPAREN,
    VATR_TOK_LBRACE,
    VATR_TOK_RBRACE,
    VATR_TOK_LBRACKET,
    VATR_TOK_RBRACKET,

    /* Comments (present for coverage; skipped by default) */
    VATR_TOK_LINE_COMMENT,
    VATR_TOK_BLOCK_COMMENT,

    VATR_TOK_COUNT /* sentinel */
} VatrTokenKind;

typedef struct VatrToken {
    VatrTokenKind kind;
    const char *start;   /* pointer into source buffer (raw lexeme) */
    uint32_t length;     /* raw lexeme length in bytes */
    uint32_t line;       /* 1-based start line */
    uint32_t col;        /* 1-based start column (bytes) */
    const char *str_value; /* STRING only: unescaped value (arena), NUL-terminated */
    uint32_t str_length;   /* STRING only: unescaped length */
} VatrToken;

/* Human-readable name of a token kind, e.g. "kw_fn", "plus". */
const char *vatr_token_kind_name(VatrTokenKind kind);

/*
 * Return the keyword kind for an identifier lexeme, or VATR_TOK_IDENTIFIER if
 * the lexeme is not a keyword. Comparison is by the (start,len) span.
 */
VatrTokenKind vatr_keyword_from_ident(const char *start, size_t len);

#endif /* VATR_TOKEN_H */
