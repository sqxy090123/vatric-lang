#ifndef VATR_LEXER_H
#define VATR_LEXER_H

#include "vatr_arena.h"
#include "vatr_error.h"
#include "vatr_token.h"

#include <stddef.h>

/*
 * VatrLexResult -- outcome of lexing a source buffer.
 *
 * tokens and errors are contiguous arrays allocated from the arena supplied by
 * the caller. They stay valid until that arena is destroyed. When error_count
 * > 0 the token stream is still valid (error-collecting lexer); it simply may
 * be truncated or contain best-effort tokens around bad regions.
 *
 * Lifetime & ownership:
 *   - src must outlive the result (tokens point into it).
 *   - arena is owned by the caller, which must destroy it after use.
 */

typedef struct VatrLexResult {
    VatrToken *tokens;
    size_t token_count;
    VatrError *errors;
    size_t error_count;
    VatrArena *arena;
} VatrLexResult;

/*
 * Lex a source buffer. Comments are skipped. The token stream always ends with
 * a single VATR_TOK_EOF token.
 */
VatrLexResult vatr_lex(const char *src, size_t len, VatrArena *arena);

/*
 * Lex a source buffer with control over comment handling.
 *   skip_comments != 0 : comments are consumed and not emitted (default).
 *   skip_comments == 0 : comments are emitted as LINE/BLOCK_COMMENT tokens.
 */
VatrLexResult vatr_lex_with_options(const char *src, size_t len,
                                    VatrArena *arena, int skip_comments);

#endif /* VATR_LEXER_H */
