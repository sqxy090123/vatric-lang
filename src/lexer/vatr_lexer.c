#include "vatr_lexer.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct Lexer {
    const char *src;
    size_t len;
    size_t pos;
    uint32_t line;
    uint32_t col;
    VatrArena *arena;
    int skip_comments;

    VatrToken *tokens;
    size_t token_count;
    size_t token_cap;
    VatrError *errors;
    size_t error_count;
    size_t error_cap;
    int fatal;
} Lexer;

static int at_eof(const Lexer *lx) { return lx->pos >= lx->len; }

static char peek(const Lexer *lx) {
    return lx->pos < lx->len ? lx->src[lx->pos] : '\0';
}

static char peek_at(const Lexer *lx, size_t off) {
    return lx->pos + off < lx->len ? lx->src[lx->pos + off] : '\0';
}

static char advance(Lexer *lx) {
    char c = lx->src[lx->pos++];
    if (c == '\n') {
        lx->line++;
        lx->col = 1;
    } else {
        lx->col++;
    }
    return c;
}

static int is_ident_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int is_ident_cont(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static int is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c - 'A' + 10;
}

static void grow_tokens(Lexer *lx) {
    size_t newcap = lx->token_cap ? lx->token_cap * 2 : 256;
    VatrToken *na = (VatrToken *)vatr_arena_alloc(lx->arena,
                                                  newcap * sizeof(VatrToken));
    if (!na) {
        lx->fatal = 1;
        return;
    }
    if (lx->token_count) {
        memcpy(na, lx->tokens, lx->token_count * sizeof(VatrToken));
    }
    lx->tokens = na;
    lx->token_cap = newcap;
}

static void grow_errors(Lexer *lx) {
    size_t newcap = lx->error_cap ? lx->error_cap * 2 : 16;
    VatrError *na = (VatrError *)vatr_arena_alloc(lx->arena,
                                                  newcap * sizeof(VatrError));
    if (!na) {
        lx->fatal = 1;
        return;
    }
    if (lx->error_count) {
        memcpy(na, lx->errors, lx->error_count * sizeof(VatrError));
    }
    lx->errors = na;
    lx->error_cap = newcap;
}

static void push_token(Lexer *lx, VatrTokenKind kind,
                       size_t start, uint32_t line, uint32_t col) {
    if (lx->fatal) return;
    if (lx->token_count == lx->token_cap) grow_tokens(lx);
    if (lx->fatal) return;
    VatrToken *t = &lx->tokens[lx->token_count++];
    t->kind = kind;
    t->start = lx->src + start;
    t->length = (uint32_t)(lx->pos - start);
    t->line = line;
    t->col = col;
    t->str_value = NULL;
    t->str_length = 0;
}

static void push_error(Lexer *lx, VatrErrorKind kind,
                       uint32_t line, uint32_t col, const char *fmt, ...) {
    if (lx->fatal) return;
    if (lx->error_count == lx->error_cap) grow_errors(lx);
    if (lx->fatal) return;
    VatrError *e = &lx->errors[lx->error_count++];
    e->kind = kind;
    e->line = line;
    e->col = col;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->message, sizeof(e->message), fmt, ap);
    va_end(ap);
}

/* --- comment scanning ------------------------------------------------ */

static void lex_line_comment(Lexer *lx, size_t start, uint32_t line, uint32_t col) {
    while (!at_eof(lx) && peek(lx) != '\n') {
        advance(lx);
    }
    if (!lx->skip_comments) {
        push_token(lx, VATR_TOK_LINE_COMMENT, start, line, col);
    }
}

static void lex_block_comment(Lexer *lx, size_t start, uint32_t line, uint32_t col) {
    int depth = 1; /* outer opening was consumed by the caller */
    while (!at_eof(lx)) {
        if (peek(lx) == '/' && peek_at(lx, 1) == '*') {
            advance(lx);
            advance(lx);
            depth++;
        } else if (peek(lx) == '*' && peek_at(lx, 1) == '/') {
            advance(lx);
            advance(lx);
            depth--;
            if (depth == 0) {
                if (!lx->skip_comments) {
                    push_token(lx, VATR_TOK_BLOCK_COMMENT, start, line, col);
                }
                return;
            }
        } else {
            advance(lx);
        }
    }
    push_error(lx, VATR_ERR_LEX_UNTERMINATED_COMMENT, line, col,
               "unterminated block comment");
    if (!lx->skip_comments) {
        push_token(lx, VATR_TOK_BLOCK_COMMENT, start, line, col);
    }
}

/* --- literals -------------------------------------------------------- */

static void lex_identifier(Lexer *lx) {
    size_t start = lx->pos;
    uint32_t line = lx->line;
    uint32_t col = lx->col;
    while (!at_eof(lx) && is_ident_cont(peek(lx))) {
        advance(lx);
    }
    size_t len = lx->pos - start;
    VatrTokenKind kind = vatr_keyword_from_ident(lx->src + start, len);
    push_token(lx, kind, start, line, col);
}

static int suffix_is_valid(const char *s, size_t n, int is_float) {
    static const char *int_suf[] = {
        "u8", "u16", "u32", "u64",
        "i8", "i16", "i32", "i64",
        "usize", "isize",
    };
    static const char *f_suf[] = { "f32", "f64" };
    const char **table = is_float ? f_suf : int_suf;
    size_t count = is_float ? 2 : 10;
    for (size_t i = 0; i < count; ++i) {
        size_t sl = strlen(table[i]);
        if (sl == n && memcmp(s, table[i], n) == 0) return 1;
    }
    return 0;
}

static void lex_number(Lexer *lx) {
    size_t start = lx->pos;
    uint32_t line = lx->line;
    uint32_t col = lx->col;
    int is_float = 0;
    char c0 = peek(lx);
    char c1 = peek_at(lx, 1);

    if (c0 == '0' && (c1 == 'x' || c1 == 'X')) {
        advance(lx);
        advance(lx);
        if (!is_hex(peek(lx))) {
            push_error(lx, VATR_ERR_LEX_BAD_NUMBER, line, col,
                       "expected hex digits after '0x'");
        }
        while (is_hex(peek(lx))) advance(lx);
    } else if (c0 == '0' && (c1 == 'b' || c1 == 'B')) {
        advance(lx);
        advance(lx);
        while (peek(lx) == '0' || peek(lx) == '1') advance(lx);
    } else if (c0 == '0' && (c1 == 'o' || c1 == 'O')) {
        advance(lx);
        advance(lx);
        while (peek(lx) >= '0' && peek(lx) <= '7') advance(lx);
    } else {
        while (isdigit((unsigned char)peek(lx))) advance(lx);
        if (peek(lx) == '.' && isdigit((unsigned char)peek_at(lx, 1))) {
            is_float = 1;
            advance(lx);
            while (isdigit((unsigned char)peek(lx))) advance(lx);
        }
        if (peek(lx) == 'e' || peek(lx) == 'E') {
            is_float = 1;
            advance(lx);
            if (peek(lx) == '+' || peek(lx) == '-') advance(lx);
            if (!isdigit((unsigned char)peek(lx))) {
                push_error(lx, VATR_ERR_LEX_BAD_NUMBER, line, col,
                           "expected exponent digits");
            } else {
                while (isdigit((unsigned char)peek(lx))) advance(lx);
            }
        }
    }

    if (is_ident_start(peek(lx))) {
        size_t suf_start = lx->pos;
        while (is_ident_cont(peek(lx))) advance(lx);
        size_t suf_len = lx->pos - suf_start;
        if (!suffix_is_valid(lx->src + suf_start, suf_len, is_float)) {
            push_error(lx, VATR_ERR_LEX_BAD_NUMBER, line, col,
                       "invalid numeric suffix '%.*s'", (int)suf_len,
                       lx->src + suf_start);
        }
    }

    push_token(lx, is_float ? VATR_TOK_FLOAT : VATR_TOK_INTEGER,
               start, line, col);
}

static void lex_string(Lexer *lx) {
    size_t start = lx->pos;
    uint32_t line = lx->line;
    uint32_t col = lx->col;
    advance(lx); /* opening quote */

    /* Upper bound: remaining source bytes. Decode in place; waste is fine
       because string literals are short in practice. */
    size_t cap = lx->len - lx->pos;
    char *buf = (char *)vatr_arena_alloc(lx->arena, cap + 1);
    if (!buf) {
        lx->fatal = 1;
        return;
    }
    size_t dlen = 0;
    int terminated = 0;

    while (!at_eof(lx)) {
        char c = peek(lx);
        if (c == '\n') {
            push_error(lx, VATR_ERR_LEX_UNTERMINATED_STRING, line, col,
                       "unterminated string literal (newline before closing quote)");
            break;
        }
        if (c == '"') {
            advance(lx);
            terminated = 1;
            break;
        }
        if (c == '\\') {
            advance(lx);
            if (at_eof(lx)) break;
            char e = advance(lx);
            switch (e) {
            case 'n': buf[dlen++] = '\n'; break;
            case 't': buf[dlen++] = '\t'; break;
            case 'r': buf[dlen++] = '\r'; break;
            case '0': buf[dlen++] = '\0'; break;
            case 'a': buf[dlen++] = '\a'; break;
            case 'b': buf[dlen++] = '\b'; break;
            case 'f': buf[dlen++] = '\f'; break;
            case 'v': buf[dlen++] = '\v'; break;
            case 'e': buf[dlen++] = 0x1b; break;
            case '\\': buf[dlen++] = '\\'; break;
            case '"': buf[dlen++] = '"'; break;
            case '\'': buf[dlen++] = '\''; break;
            case 'x': {
                if (lx->pos + 2 > lx->len ||
                    !is_hex(peek(lx)) || !is_hex(peek_at(lx, 1))) {
                    push_error(lx, VATR_ERR_LEX_BAD_ESCAPE, line, col,
                               "invalid '\\x' escape in string");
                    buf[dlen++] = 'x';
                } else {
                    char h1 = advance(lx);
                    char h2 = advance(lx);
                    buf[dlen++] = (char)((hex_val(h1) << 4) | hex_val(h2));
                }
                break;
            }
            default:
                push_error(lx, VATR_ERR_LEX_BAD_ESCAPE, line, col,
                           "unknown escape sequence '\\%c'", e);
                buf[dlen++] = e;
                break;
            }
        } else {
            buf[dlen++] = advance(lx);
        }
    }

    if (!terminated) {
        push_error(lx, VATR_ERR_LEX_UNTERMINATED_STRING, line, col,
                   "unterminated string literal");
    }
    buf[dlen] = '\0';

    push_token(lx, VATR_TOK_STRING, start, line, col);
    if (lx->fatal) return;
    VatrToken *t = &lx->tokens[lx->token_count - 1];
    t->str_value = buf;
    t->str_length = (uint32_t)dlen;
}

/* Decode one character-literal body into a single byte. Handles the same
 * escape sequences as string literals (\n \t \r \0 \\ \' \xNN ...). Stores
 * the decoded byte in the token's str_value (one byte, NUL-terminated) so the
 * parser and backends can read it as an ASCII value. */
static void lex_char(Lexer *lx) {
    size_t start = lx->pos;
    uint32_t line = lx->line;
    uint32_t col = lx->col;
    advance(lx); /* opening single quote */

    char *buf = (char *)vatr_arena_alloc(lx->arena, 2);
    if (!buf) {
        lx->fatal = 1;
        return;
    }
    unsigned char code = 0;
    int have = 0;

    if (!at_eof(lx)) {
        char c = peek(lx);
        if (c == '\\') {
            advance(lx);
            if (!at_eof(lx)) {
                char e = advance(lx);
                switch (e) {
                case 'n': code = '\n'; have = 1; break;
                case 't': code = '\t'; have = 1; break;
                case 'r': code = '\r'; have = 1; break;
                case '0': code = '\0'; have = 1; break;
                case 'a': code = '\a'; have = 1; break;
                case 'b': code = '\b'; have = 1; break;
                case 'f': code = '\f'; have = 1; break;
                case 'v': code = '\v'; have = 1; break;
                case 'e': code = 0x1b; have = 1; break;
                case '\\': code = '\\'; have = 1; break;
                case '\'': code = '\''; have = 1; break;
                case '"': code = '"'; have = 1; break;
                case 'x': {
                    if (lx->pos + 2 > lx->len ||
                        !is_hex(peek(lx)) || !is_hex(peek_at(lx, 1))) {
                        push_error(lx, VATR_ERR_LEX_BAD_ESCAPE, line, col,
                                   "invalid '\\x' escape in char literal");
                    } else {
                        char h1 = advance(lx);
                        char h2 = advance(lx);
                        code = (unsigned char)((hex_val(h1) << 4) | hex_val(h2));
                        have = 1;
                    }
                    break;
                }
                default:
                    push_error(lx, VATR_ERR_LEX_BAD_ESCAPE, line, col,
                               "unknown escape sequence '\\%c' in char literal",
                               e);
                    code = (unsigned char)e;
                    have = 1;
                    break;
                }
            }
        } else if (c == '\'') {
            push_error(lx, VATR_ERR_LEX_ILLEGAL_CHARACTER, line, col,
                       "empty character literal");
        } else {
            code = (unsigned char)advance(lx);
            have = 1;
        }
    }

    if (!at_eof(lx) && peek(lx) == '\'') {
        advance(lx); /* closing quote */
    } else {
        push_error(lx, VATR_ERR_LEX_ILLEGAL_CHARACTER, line, col,
                   "unterminated character literal (missing closing quote)");
    }
    (void)start;

    if (!have) code = 0;
    buf[0] = (char)code;
    buf[1] = '\0';

    push_token(lx, VATR_TOK_CHAR, start, line, col);
    if (lx->fatal) return;
    VatrToken *t = &lx->tokens[lx->token_count - 1];
    t->str_value = buf;
    t->str_length = 1;
}

/* --- operators ------------------------------------------------------- */

static void lex_operator(Lexer *lx) {
    size_t start = lx->pos;
    uint32_t line = lx->line;
    uint32_t col = lx->col;
    char c = advance(lx);
    switch (c) {
    case '+': push_token(lx, VATR_TOK_PLUS, start, line, col); break;
    case '*': push_token(lx, VATR_TOK_STAR, start, line, col); break;
    case '/': push_token(lx, VATR_TOK_SLASH, start, line, col); break;
    case '%': push_token(lx, VATR_TOK_PERCENT, start, line, col); break;
    case '.': {
        if (peek(lx) == '.') { advance(lx); push_token(lx, VATR_TOK_DOTDOT, start, line, col); }
        else push_token(lx, VATR_TOK_DOT, start, line, col);
        break;
    }
    case ',': push_token(lx, VATR_TOK_COMMA, start, line, col); break;
    case ';': push_token(lx, VATR_TOK_SEMI, start, line, col); break;
    case '(': push_token(lx, VATR_TOK_LPAREN, start, line, col); break;
    case ')': push_token(lx, VATR_TOK_RPAREN, start, line, col); break;
    case '{': push_token(lx, VATR_TOK_LBRACE, start, line, col); break;
    case '}': push_token(lx, VATR_TOK_RBRACE, start, line, col); break;
    case '[': push_token(lx, VATR_TOK_LBRACKET, start, line, col); break;
    case ']': push_token(lx, VATR_TOK_RBRACKET, start, line, col); break;
    case '-':
        if (peek(lx) == '>') { advance(lx); push_token(lx, VATR_TOK_ARROW, start, line, col); }
        else push_token(lx, VATR_TOK_MINUS, start, line, col);
        break;
    case '=':
        if (peek(lx) == '=') { advance(lx); push_token(lx, VATR_TOK_EQEQ, start, line, col); }
        else if (peek(lx) == '>') { advance(lx); push_token(lx, VATR_TOK_FATARROW, start, line, col); }
        else push_token(lx, VATR_TOK_ASSIGN, start, line, col);
        break;
    case '!':
        if (peek(lx) == '=') { advance(lx); push_token(lx, VATR_TOK_NEQ, start, line, col); }
        else push_token(lx, VATR_TOK_BANG, start, line, col);
        break;
    case '<':
        if (peek(lx) == '<') { advance(lx); push_token(lx, VATR_TOK_SHL, start, line, col); }
        else if (peek(lx) == '=') { advance(lx); push_token(lx, VATR_TOK_LE, start, line, col); }
        else push_token(lx, VATR_TOK_LT, start, line, col);
        break;
    case '>':
        if (peek(lx) == '>') { advance(lx); push_token(lx, VATR_TOK_SHR, start, line, col); }
        else if (peek(lx) == '=') { advance(lx); push_token(lx, VATR_TOK_GE, start, line, col); }
        else push_token(lx, VATR_TOK_GT, start, line, col);
        break;
    case '&':
        if (peek(lx) == '&') { advance(lx); push_token(lx, VATR_TOK_ANDAND, start, line, col); }
        else push_token(lx, VATR_TOK_AMP, start, line, col);
        break;
    case '|':
        if (peek(lx) == '|') { advance(lx); push_token(lx, VATR_TOK_OROR, start, line, col); }
        else push_token(lx, VATR_TOK_PIPE, start, line, col);
        break;
    case '^':
        push_token(lx, VATR_TOK_CARET, start, line, col);
        break;
    case '~':
        push_token(lx, VATR_TOK_TILDE, start, line, col);
        break;
    case ':':
        if (peek(lx) == ':') { advance(lx); push_token(lx, VATR_TOK_COLONCOLON, start, line, col); }
        else push_token(lx, VATR_TOK_COLON, start, line, col);
        break;
    default:
        push_error(lx, VATR_ERR_LEX_ILLEGAL_CHARACTER, line, col,
                   "unexpected character '%c' (0x%02x)", c, (unsigned char)c);
        break;
    }
}

/* --- driver ---------------------------------------------------------- */

static void run(Lexer *lx) {
    while (!at_eof(lx)) {
        char c = peek(lx);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
            c == '\v' || c == '\f') {
            advance(lx);
            continue;
        }
        if (is_ident_start(c)) {
            lex_identifier(lx);
            continue;
        }
        if (isdigit((unsigned char)c)) {
            lex_number(lx);
            continue;
        }
        if (c == '"') {
            lex_string(lx);
            continue;
        }
        if (c == '\'') {
            lex_char(lx);
            continue;
        }
        if (c == '/') {
            if (peek_at(lx, 1) == '/') {
                size_t start = lx->pos;
                uint32_t line = lx->line, col = lx->col;
                advance(lx); /* '/' */
                advance(lx); /* '/' */
                lex_line_comment(lx, start, line, col);
                continue;
            }
            if (peek_at(lx, 1) == '*') {
                size_t start = lx->pos;
                uint32_t line = lx->line, col = lx->col;
                advance(lx); /* '/' */
                advance(lx); /* '*' */
                lex_block_comment(lx, start, line, col);
                continue;
            }
            lex_operator(lx); /* '/' as division */
            continue;
        }
        lex_operator(lx);
    }
    push_token(lx, VATR_TOK_EOF, lx->pos, lx->line, lx->col);
}

VatrLexResult vatr_lex_with_options(const char *src, size_t len,
                                    VatrArena *arena, int skip_comments) {
    VatrLexResult res;
    res.tokens = NULL;
    res.token_count = 0;
    res.errors = NULL;
    res.error_count = 0;
    res.arena = arena;

    Lexer lx;
    lx.src = src;
    lx.len = len;
    lx.pos = 0;
    lx.line = 1;
    lx.col = 1;
    lx.arena = arena;
    lx.skip_comments = skip_comments;
    lx.tokens = NULL;
    lx.token_count = 0;
    lx.token_cap = 0;
    lx.errors = NULL;
    lx.error_count = 0;
    lx.error_cap = 0;
    lx.fatal = 0;

    run(&lx);

    res.tokens = lx.tokens;
    res.token_count = lx.token_count;
    res.errors = lx.errors;
    res.error_count = lx.error_count;
    return res;
}

VatrLexResult vatr_lex(const char *src, size_t len, VatrArena *arena) {
    return vatr_lex_with_options(src, len, arena, 1);
}
