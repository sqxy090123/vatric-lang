#include "vatr_token.h"

#include <stddef.h>
#include <string.h>

const char *vatr_token_kind_name(VatrTokenKind kind) {
    switch (kind) {
    case VATR_TOK_EOF: return "eof";
    case VATR_TOK_IDENTIFIER: return "identifier";
    case VATR_TOK_INTEGER: return "integer";
    case VATR_TOK_FLOAT: return "float";
    case VATR_TOK_STRING: return "string";
    case VATR_TOK_CHAR: return "char";
    case VATR_TOK_KW_PUBLIC: return "kw_public";
    case VATR_TOK_KW_PRIVATE: return "kw_private";
    case VATR_TOK_KW_VOID: return "kw_void";
    case VATR_TOK_KW_VAR: return "kw_var";
    case VATR_TOK_KW_CONST: return "kw_const";
    case VATR_TOK_KW_INT: return "kw_int";
    case VATR_TOK_KW_FLOAT: return "kw_float";
    case VATR_TOK_KW_STRUCT: return "kw_struct";
    case VATR_TOK_KW_LAYOUT: return "kw_layout";
    case VATR_TOK_KW_ALIGN: return "kw_align";
    case VATR_TOK_KW_PACK: return "kw_pack";
    case VATR_TOK_KW_KERNEL: return "kw_kernel";
    case VATR_TOK_KW_PARALLEL_FOR: return "kw_parallel_for";
    case VATR_TOK_KW_SPAWN: return "kw_spawn";
    case VATR_TOK_KW_SYNC: return "kw_sync";
    case VATR_TOK_KW_RETURN: return "kw_return";
    case VATR_TOK_KW_IF: return "kw_if";
    case VATR_TOK_KW_ELSE: return "kw_else";
    case VATR_TOK_KW_WHILE: return "kw_while";
    case VATR_TOK_KW_FOR: return "kw_for";
    case VATR_TOK_KW_BREAK: return "kw_break";
    case VATR_TOK_KW_CONTINUE: return "kw_continue";
    case VATR_TOK_KW_TRUE: return "kw_true";
    case VATR_TOK_KW_FALSE: return "kw_false";
    case VATR_TOK_KW_EXTERN: return "kw_extern";
    case VATR_TOK_KW_ENUM: return "kw_enum";
    case VATR_TOK_KW_MATCH: return "kw_match";
    case VATR_TOK_KW_USE: return "kw_use";
    case VATR_TOK_KW_AS: return "kw_as";
    case VATR_TOK_PLUS: return "plus";
    case VATR_TOK_MINUS: return "minus";
    case VATR_TOK_STAR: return "star";
    case VATR_TOK_SLASH: return "slash";
    case VATR_TOK_PERCENT: return "percent";
    case VATR_TOK_EQEQ: return "eqeq";
    case VATR_TOK_NEQ: return "neq";
    case VATR_TOK_LT: return "lt";
    case VATR_TOK_GT: return "gt";
    case VATR_TOK_LE: return "le";
    case VATR_TOK_GE: return "ge";
    case VATR_TOK_ANDAND: return "andand";
    case VATR_TOK_OROR: return "oror";
    case VATR_TOK_BANG: return "bang";
    case VATR_TOK_AMP: return "amp";
    case VATR_TOK_PIPE: return "pipe";
    case VATR_TOK_CARET: return "caret";
    case VATR_TOK_TILDE: return "tilde";
    case VATR_TOK_SHL: return "shl";
    case VATR_TOK_SHR: return "shr";
    case VATR_TOK_ASSIGN: return "assign";
    case VATR_TOK_ARROW: return "arrow";
    case VATR_TOK_FATARROW: return "fatarrow";
    case VATR_TOK_COLONCOLON: return "coloncolon";
    case VATR_TOK_DOT: return "dot";
    case VATR_TOK_DOTDOT: return "dotdot";
    case VATR_TOK_COMMA: return "comma";
    case VATR_TOK_SEMI: return "semi";
    case VATR_TOK_COLON: return "colon";
    case VATR_TOK_LPAREN: return "lparen";
    case VATR_TOK_RPAREN: return "rparen";
    case VATR_TOK_LBRACE: return "lbrace";
    case VATR_TOK_RBRACE: return "rbrace";
    case VATR_TOK_LBRACKET: return "lbracket";
    case VATR_TOK_RBRACKET: return "rbracket";
    case VATR_TOK_LINE_COMMENT: return "line_comment";
    case VATR_TOK_BLOCK_COMMENT: return "block_comment";
    default: return "unknown";
    }
}

typedef struct {
    const char *text;
    VatrTokenKind kind;
} KeywordEntry;

static const KeywordEntry kKeywords[] = {
    {"public", VATR_TOK_KW_PUBLIC},
    {"private", VATR_TOK_KW_PRIVATE},
    {"void", VATR_TOK_KW_VOID},
    {"var", VATR_TOK_KW_VAR},
    {"const", VATR_TOK_KW_CONST},
    {"int", VATR_TOK_KW_INT},
    {"float", VATR_TOK_KW_FLOAT},
    {"struct", VATR_TOK_KW_STRUCT},
    {"layout", VATR_TOK_KW_LAYOUT},
    {"align", VATR_TOK_KW_ALIGN},
    {"pack", VATR_TOK_KW_PACK},
    {"kernel", VATR_TOK_KW_KERNEL},
    {"parallel_for", VATR_TOK_KW_PARALLEL_FOR},
    {"spawn", VATR_TOK_KW_SPAWN},
    {"sync", VATR_TOK_KW_SYNC},
    {"return", VATR_TOK_KW_RETURN},
    {"if", VATR_TOK_KW_IF},
    {"else", VATR_TOK_KW_ELSE},
    {"while", VATR_TOK_KW_WHILE},
    {"for", VATR_TOK_KW_FOR},
    {"break", VATR_TOK_KW_BREAK},
    {"continue", VATR_TOK_KW_CONTINUE},
    {"true", VATR_TOK_KW_TRUE},
    {"false", VATR_TOK_KW_FALSE},
    {"extern", VATR_TOK_KW_EXTERN},
    {"enum", VATR_TOK_KW_ENUM},
    {"match", VATR_TOK_KW_MATCH},
    {"use", VATR_TOK_KW_USE},
    {"as", VATR_TOK_KW_AS},
};

VatrTokenKind vatr_keyword_from_ident(const char *start, size_t len) {
    for (size_t i = 0; i < sizeof(kKeywords) / sizeof(kKeywords[0]); ++i) {
        size_t kw_len = strlen(kKeywords[i].text);
        if (kw_len == len && memcmp(start, kKeywords[i].text, len) == 0) {
            return kKeywords[i].kind;
        }
    }
    return VATR_TOK_IDENTIFIER;
}
