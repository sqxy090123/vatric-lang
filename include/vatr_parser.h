#ifndef VATR_PARSER_H
#define VATR_PARSER_H

#include "vatr_arena.h"
#include "vatr_ast.h"
#include "vatr_error.h"
#include "vatr_token.h"

#include <stddef.h>

/*
 * VatrParseResult -- outcome of parsing a token stream.
 *
 * program is a VATR_NODE_PROGRAM node (NULL only on fatal OOM). errors is a
 * contiguous array from the arena. Errors are collected, not fail-fast: the
 * parser uses panic-mode recovery, so a partial AST is still produced and the
 * token stream after an error is synchronised to the next ';' or '}'.
 *
 * Lifetime & ownership:
 *   - All AST and error storage is owned by the arena passed to vatr_parse.
 *   - tokens must outlive the result (nodes point into the token stream).
 */

typedef struct VatrParseResult {
    VatrNode *program;
    VatrError *errors;
    size_t error_count;
    VatrArena *arena;
} VatrParseResult;

/* Parse a token stream (as produced by vatr_lex) into an AST. */
VatrParseResult vatr_parse(const VatrToken *tokens, size_t token_count,
                           VatrArena *arena);

#endif /* VATR_PARSER_H */
