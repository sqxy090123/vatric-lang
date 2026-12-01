#ifndef VATR_ERROR_H
#define VATR_ERROR_H

#include <stdint.h>

/*
 * VatrError -- explicit, value-carrying diagnostic.
 *
 * Error handling follows the project convention: no setjmp/longjmp, no
 * exception-like control flow. Functions report failures through these structs
 * and/or return NULL / error counts, letting the caller inspect and decide.
 *
 * Lifetime & ownership:
 *   - VatrError is a plain value struct; copying it is safe.
 *   - message is a fixed-size inline buffer owned by the struct.
 */

typedef enum VatrErrorKind {
    VATR_ERR_NONE = 0,

    /* Lexing */
    VATR_ERR_LEX_UNTERMINATED_STRING,
    VATR_ERR_LEX_UNTERMINATED_COMMENT,
    VATR_ERR_LEX_ILLEGAL_CHARACTER,
    VATR_ERR_LEX_BAD_NUMBER,
    VATR_ERR_LEX_BAD_ESCAPE,
    VATR_ERR_LEX_UNEXPECTED_EOF,

    /* Parsing */
    VATR_ERR_PARSE,

    /* Type checking */
    VATR_ERR_TYPE,

    /* Code generation */
    VATR_ERR_CODEGEN,

    /* I/O */
    VATR_ERR_IO_OPEN_FAILED,
    VATR_ERR_IO_READ_FAILED,

    /* CLI */
    VATR_ERR_CLI_USAGE,

    /* boundary: kinds at/after this are warnings, not errors */
    VATR_ERR_KIND_COUNT,

    /* Warnings */
    VATR_WARN_CACHE_LINE,

    VATR_WARN_KIND_COUNT
} VatrErrorKind;

typedef struct VatrError {
    VatrErrorKind kind;
    uint32_t line; /* 1-based */
    uint32_t col;  /* 1-based, byte column */
    char message[256];
} VatrError;

/* Fill *e with kind/line/col and a formatted message. Returns e. */
VatrError *vatr_error_set(VatrError *e, VatrErrorKind kind,
                          uint32_t line, uint32_t col,
                          const char *fmt, ...);

/* Human-readable name of an error kind (e.g. "lex unterminated string"). */
const char *vatr_error_kind_name(VatrErrorKind kind);

/* Non-zero if kind denotes a warning rather than a hard error. */
int vatr_error_is_warning(VatrErrorKind kind);

#endif /* VATR_ERROR_H */
