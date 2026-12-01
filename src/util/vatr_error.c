#include "vatr_error.h"

#include <stdarg.h>
#include <stdio.h>

VatrError *vatr_error_set(VatrError *e, VatrErrorKind kind,
                          uint32_t line, uint32_t col,
                          const char *fmt, ...) {
    e->kind = kind;
    e->line = line;
    e->col = col;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->message, sizeof(e->message), fmt, ap);
    va_end(ap);
    return e;
}

const char *vatr_error_kind_name(VatrErrorKind kind) {
    switch (kind) {
    case VATR_ERR_NONE: return "none";
    case VATR_ERR_LEX_UNTERMINATED_STRING: return "lex unterminated string";
    case VATR_ERR_LEX_UNTERMINATED_COMMENT: return "lex unterminated comment";
    case VATR_ERR_LEX_ILLEGAL_CHARACTER: return "lex illegal character";
    case VATR_ERR_LEX_BAD_NUMBER: return "lex bad number";
    case VATR_ERR_LEX_BAD_ESCAPE: return "lex bad escape sequence";
    case VATR_ERR_LEX_UNEXPECTED_EOF: return "lex unexpected end of file";
    case VATR_ERR_PARSE: return "parse error";
    case VATR_ERR_TYPE: return "type error";
    case VATR_ERR_CODEGEN: return "codegen error";
    case VATR_ERR_IO_OPEN_FAILED: return "io open failed";
    case VATR_ERR_IO_READ_FAILED: return "io read failed";
    case VATR_ERR_CLI_USAGE: return "cli usage error";
    case VATR_WARN_CACHE_LINE: return "cache line warning";
    default: return "unknown error";
    }
}

int vatr_error_is_warning(VatrErrorKind kind) {
    return kind >= VATR_ERR_KIND_COUNT;
}
