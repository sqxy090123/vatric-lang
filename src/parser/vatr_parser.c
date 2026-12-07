#include "vatr_parser.h"

#include <stdio.h>
#include <string.h>

typedef struct Parser {
    const VatrToken *toks;
    size_t count;
    size_t pos;
    VatrArena *arena;
    VatrError *errors;
    size_t error_count;
    size_t error_cap;
    int fatal;
    /* Recursion depth of the expression parser. Guards against stack
     * exhaustion from adversarially nested parentheses (e.g.((((...))))). */
    size_t depth;
    /* Set of known type names: builtin scalars plus struct names. Used to
     * disambiguate `type name;` declarations from expression statements. */
    VatrToken *type_names;
    size_t type_name_count;
    size_t type_name_cap;
} Parser;

static int is_lexeme(const VatrToken *t, const char *s);

/* Builtin scalar type names (non-keyword identifiers). */
static const char *kBuiltinTypes[] = {
    "bool", "i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64",
    "isize", "usize", "f32", "f64",
    /* `byte` is an alias for `u8` (byte is a byte string / byte pointer) */
    "byte",
};

static int parser_is_builtin_type(const Parser *p, const VatrToken *t) {
    (void)p;
    for (size_t i = 0; i < sizeof(kBuiltinTypes) / sizeof(kBuiltinTypes[0]); i++) {
        if (is_lexeme(t, kBuiltinTypes[i])) return 1;
    }
    return 0;
}

static int parser_is_type_name(const Parser *p, const VatrToken *t) {
    if (parser_is_builtin_type(p, t)) return 1;
    for (size_t i = 0; i < p->type_name_count; i++) {
        const VatrToken *tn = &p->type_names[i];
        if (tn->length == t->length && memcmp(tn->start, t->start, t->length) == 0) {
            return 1;
        }
    }
    return 0;
}

static void parser_add_type_name(Parser *p, const VatrToken *name) {
    if (parser_is_type_name(p, name)) return;
    if (p->type_name_count == p->type_name_cap) {
        size_t nc = p->type_name_cap ? p->type_name_cap * 2 : 16;
        VatrToken *na = (VatrToken *)vatr_arena_alloc(p->arena, nc * sizeof(VatrToken));
        if (!na) { p->fatal = 1; return; }
        if (p->type_name_count) {
            memcpy(na, p->type_names, p->type_name_count * sizeof(VatrToken));
        }
        p->type_names = na;
        p->type_name_cap = nc;
    }
    p->type_names[p->type_name_count++] = *name;
}

/* Pre-scan top-level tokens (brace depth 0) to collect struct names so a
 * function may use a struct type declared later in the file. */
static void prescan_struct_names(Parser *p) {
    int depth = 0;
    for (size_t i = 0; i < p->count; i++) {
        VatrTokenKind k = p->toks[i].kind;
        if (k == VATR_TOK_LBRACE) { depth++; continue; }
        if (k == VATR_TOK_RBRACE) { if (depth > 0) depth--; continue; }
        if (depth == 0 && k == VATR_TOK_KW_STRUCT && i + 1 < p->count &&
            p->toks[i + 1].kind == VATR_TOK_IDENTIFIER) {
            parser_add_type_name(p, &p->toks[i + 1]);
        }
    }
}

/* --- token helpers ---------------------------------------------------- */

static const VatrToken *cur(const Parser *p) {
    if (p->pos >= p->count) {
        return &p->toks[p->count - 1]; /* EOF */
    }
    return &p->toks[p->pos];
}

static VatrTokenKind cur_kind(const Parser *p) { return cur(p)->kind; }

static VatrTokenKind peek_kind(const Parser *p, size_t off) {
    size_t i = p->pos + off;
    if (i >= p->count) return VATR_TOK_EOF;
    return p->toks[i].kind;
}

static void advance(Parser *p) {
    if (p->pos < p->count - 1) {
        p->pos++;
    }
}

static int check(const Parser *p, VatrTokenKind k) { return cur_kind(p) == k; }

static const VatrToken *accept(Parser *p, VatrTokenKind k) {
    if (check(p, k)) {
        const VatrToken *t = cur(p);
        advance(p);
        return t;
    }
    return NULL;
}

static int is_lexeme(const VatrToken *t, const char *s) {
    size_t n = strlen(s);
    return t->length == n && memcmp(t->start, s, n) == 0;
}

/* --- error handling --------------------------------------------------- */

static void grow_errors(Parser *p) {
    size_t newcap = p->error_cap ? p->error_cap * 2 : 16;
    VatrError *na = (VatrError *)vatr_arena_alloc(p->arena,
                                                  newcap * sizeof(VatrError));
    if (!na) {
        p->fatal = 1;
        return;
    }
    if (p->error_count) {
        memcpy(na, p->errors, p->error_count * sizeof(VatrError));
    }
    p->errors = na;
    p->error_cap = newcap;
}

static void parse_error(Parser *p, const VatrToken *tok,
                        const char *expected) {
    if (p->fatal) return;
    if (p->error_count == p->error_cap) grow_errors(p);
    if (p->fatal) return;
    VatrError *e = &p->errors[p->error_count++];
    e->kind = VATR_ERR_PARSE;
    e->line = tok->line;
    e->col = tok->col;
    snprintf(e->message, sizeof(e->message),
             "expected %s, found %s", expected,
             vatr_token_kind_name(tok->kind));
}

/* Panic-mode recovery: skip to just after ';', or stop at '}' / EOF. */
static void synchronize(Parser *p) {
    while (p->pos < p->count) {
        VatrTokenKind k = cur_kind(p);
        if (k == VATR_TOK_SEMI) {
            advance(p);
            return;
        }
        if (k == VATR_TOK_RBRACE || k == VATR_TOK_EOF) {
            return;
        }
        advance(p);
    }
}

static const VatrToken *expect(Parser *p, VatrTokenKind k) {
    if (check(p, k)) {
        const VatrToken *t = cur(p);
        advance(p);
        return t;
    }
    parse_error(p, cur(p), vatr_token_kind_name(k));
    synchronize(p);
    return NULL;
}

/* --- node helpers ----------------------------------------------------- */

static VatrNode *new_node(Parser *p, VatrNodeKind k, const VatrToken *t) {
    return vatr_node_new(p->arena, k, t->line, t->col);
}

static uint64_t parse_int_prefix(const char *s, size_t n) {
    uint64_t v = 0;
    size_t i = 0;
    int base = 10;
    if (i + 1 < n && s[i] == '0' &&
        (s[i + 1] == 'x' || s[i + 1] == 'X')) { base = 16; i += 2; }
    else if (i + 1 < n && s[i] == '0' &&
             (s[i + 1] == 'b' || s[i + 1] == 'B')) { base = 2; i += 2; }
    else if (i + 1 < n && s[i] == '0' &&
             (s[i + 1] == 'o' || s[i + 1] == 'O')) { base = 8; i += 2; }
    while (i < n) {
        char c = s[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else break;
        if (d >= base) break;
        v = v * (uint64_t)base + (uint64_t)d;
        i++;
    }
    return v;
}

static uint64_t expr_to_u64(const VatrNode *n) {
    if (n && n->kind == VATR_NODE_INT_LIT) {
        return parse_int_prefix(n->u.int_lit.tok.start, n->u.int_lit.tok.length);
    }
    return 0;
}

static VatrNode *binary(Parser *p, VatrNode *lhs, VatrTokenKind op,
                        VatrNode *rhs) {
    VatrNode *n = vatr_node_new(p->arena, VATR_NODE_BINARY, lhs->line, lhs->col);
    n->u.binary.op = op;
    n->u.binary.lhs = lhs;
    n->u.binary.rhs = rhs;
    return n;
}

/* --- forward declarations -------------------------------------------- */

static VatrNode *parse_expr(Parser *p);
static VatrNode *parse_type(Parser *p);
static VatrNode *parse_block(Parser *p);
static VatrNode *parse_item(Parser *p);
static VatrNode *parse_stmt(Parser *p);
static VatrNode *parse_postfix(Parser *p);
static VatrNode *parse_match(Parser *p);
static VatrNode *parse_enum(Parser *p);

/* --- expressions (precedence climbing, explicit per-level functions) -- */

static VatrNode *parse_primary(Parser *p) {
    const VatrToken *t = cur(p);
    switch (cur_kind(p)) {
    case VATR_TOK_INTEGER: {
        advance(p);
        VatrNode *n = new_node(p, VATR_NODE_INT_LIT, t);
        n->u.int_lit.tok = *t;
        return n;
    }
    case VATR_TOK_CHAR: {
        advance(p);
        VatrNode *n = new_node(p, VATR_NODE_CHAR_LIT, t);
        n->u.char_lit.tok = *t;
        return n;
    }
    case VATR_TOK_FLOAT: {
        advance(p);
        VatrNode *n = new_node(p, VATR_NODE_FLOAT_LIT, t);
        n->u.float_lit.tok = *t;
        return n;
    }
    case VATR_TOK_STRING: {
        advance(p);
        VatrNode *n = new_node(p, VATR_NODE_STRING_LIT, t);
        n->u.string_lit.tok = *t;
        return n;
    }
    case VATR_TOK_KW_TRUE:
    case VATR_TOK_KW_FALSE: {
        int val = cur_kind(p) == VATR_TOK_KW_TRUE;
        advance(p);
        VatrNode *n = new_node(p, VATR_NODE_BOOL_LIT, t);
        n->u.bool_lit.value = val;
        return n;
    }
    case VATR_TOK_IDENTIFIER: {
        advance(p);
        /* A scoped reference `a::b[::c...][(args)]`: enum constructors
         * (`TokenKind::INT(5)`), module calls (`mem::arena_alloc(x)`) and
         * module-qualified enum constructors (`types::Color::Red`) all take
         * this shape. The type checker disambiguates them semantically. */
        if (check(p, VATR_TOK_COLONCOLON)) {
            VatrNode *n = new_node(p, VATR_NODE_SCOPED_REF, t);
            VatrNode *first = new_node(p, VATR_NODE_IDENT, t);
            first->u.ident.name = *t;
            vatr_node_list_push(p->arena, &n->u.scoped_ref.prefix, first);
            while (accept(p, VATR_TOK_COLONCOLON)) {
                const VatrToken *seg = expect(p, VATR_TOK_IDENTIFIER);
                if (!seg) break;
                if (check(p, VATR_TOK_COLONCOLON)) {
                    VatrNode *pn = new_node(p, VATR_NODE_IDENT, seg);
                    pn->u.ident.name = *seg;
                    vatr_node_list_push(p->arena, &n->u.scoped_ref.prefix, pn);
                    continue;
                }
                n->u.scoped_ref.name = *seg;
                break;
            }
            n->u.scoped_ref.has_args = 0;
            if (check(p, VATR_TOK_LPAREN)) {
                advance(p);
                n->u.scoped_ref.has_args = 1;
                if (!check(p, VATR_TOK_RPAREN)) {
                    do {
                        VatrNode *a = parse_expr(p);
                        if (a) vatr_node_list_push(p->arena, &n->u.scoped_ref.args, a);
                    } while (accept(p, VATR_TOK_COMMA));
                }
                expect(p, VATR_TOK_RPAREN);
            }
            return n;
        }
        VatrNode *n = new_node(p, VATR_NODE_IDENT, t);
        n->u.ident.name = *t;
        return n;
    }
    case VATR_TOK_LPAREN: {
        advance(p);
        VatrNode *e = parse_expr(p);
        expect(p, VATR_TOK_RPAREN);
        return e;
    }
    case VATR_TOK_KW_SPAWN: {
        advance(p);
        VatrNode *call = parse_postfix(p);
        VatrNode *n = new_node(p, VATR_NODE_SPAWN, t);
        n->u.spawn.call = call;
        return n;
    }
    case VATR_TOK_KW_SYNC: {
        advance(p);
        VatrNode *n = new_node(p, VATR_NODE_SYNC, t);
        /* `sync <handle>` -- the handle is the spawn value to join. */
        size_t before = p->error_count;
        n->u.sync.handle = parse_expr(p);
        if (!n->u.sync.handle && p->error_count == before) {
            parse_error(p, t, "expected a spawn handle after `sync`");
            synchronize(p);
        }
        return n;
    }
    default:
        parse_error(p, t, "expression");
        synchronize(p);
        return NULL;
    }
}

static VatrNode *parse_postfix(Parser *p) {
    VatrNode *expr = parse_primary(p);
    if (!expr) return NULL;
    while (1) {
        if (check(p, VATR_TOK_DOT) || check(p, VATR_TOK_ARROW)) {
            const VatrToken *op = cur(p);
            int via_arrow = check(p, VATR_TOK_ARROW);
            advance(p);
            const VatrToken *f = expect(p, VATR_TOK_IDENTIFIER);
            VatrNode *n = new_node(p, VATR_NODE_FIELD, op);
            n->u.field.base = expr;
            n->u.field.field = f ? *f : (VatrToken){0};
            n->u.field.via_arrow = via_arrow;
            expr = n;
        } else if (check(p, VATR_TOK_LPAREN)) {
            const VatrToken *op = cur(p);
            advance(p);
            VatrNode *n = new_node(p, VATR_NODE_CALL, op);
            n->u.call.callee = expr;
            n->u.call.args.count = 0;
            n->u.call.args.cap = 0;
            n->u.call.args.items = NULL;
            if (!check(p, VATR_TOK_RPAREN)) {
                do {
                    VatrNode *a = parse_expr(p);
                    if (a) vatr_node_list_push(p->arena, &n->u.call.args, a);
                } while (accept(p, VATR_TOK_COMMA));
            }
            expect(p, VATR_TOK_RPAREN);
            expr = n;
        } else if (check(p, VATR_TOK_LBRACKET)) {
            const VatrToken *op = cur(p);
            advance(p);
            VatrNode *idx = parse_expr(p);
            expect(p, VATR_TOK_RBRACKET);
            VatrNode *n = new_node(p, VATR_NODE_INDEX, op);
            n->u.index.base = expr;
            n->u.index.index = idx;
            expr = n;
        } else {
            break;
        }
    }
    return expr;
}

static VatrNode *parse_unary(Parser *p) {
    const VatrToken *t = cur(p);
    switch (cur_kind(p)) {
    case VATR_TOK_BANG:
    case VATR_TOK_TILDE:
    case VATR_TOK_MINUS:
    case VATR_TOK_PLUS:
    case VATR_TOK_STAR:    /* *p  dereference */
    case VATR_TOK_AMP: {   /* &x  address-of */
        VatrTokenKind op = cur_kind(p);
        advance(p);
        VatrNode *operand = parse_unary(p);
        VatrNode *n = new_node(p, VATR_NODE_UNARY, t);
        n->u.unary.op = op;
        n->u.unary.operand = operand;
        return n;
    }
    default:
        return parse_postfix(p);
    }
}

static VatrNode *parse_multiplicative(Parser *p) {
    VatrNode *l = parse_unary(p);
    if (!l) return NULL;
    while (check(p, VATR_TOK_STAR) || check(p, VATR_TOK_SLASH) ||
           check(p, VATR_TOK_PERCENT)) {
        VatrTokenKind op = cur_kind(p);
        advance(p);
        VatrNode *r = parse_unary(p);
        l = binary(p, l, op, r);
    }
    return l;
}

static VatrNode *parse_additive(Parser *p) {
    VatrNode *l = parse_multiplicative(p);
    if (!l) return NULL;
    while (check(p, VATR_TOK_PLUS) || check(p, VATR_TOK_MINUS)) {
        VatrTokenKind op = cur_kind(p);
        advance(p);
        VatrNode *r = parse_multiplicative(p);
        l = binary(p, l, op, r);
    }
    return l;
}

static VatrNode *parse_shift(Parser *p) {
    VatrNode *l = parse_additive(p);
    if (!l) return NULL;
    while (check(p, VATR_TOK_SHL) || check(p, VATR_TOK_SHR)) {
        VatrTokenKind op = cur_kind(p);
        advance(p);
        VatrNode *r = parse_additive(p);
        l = binary(p, l, op, r);
    }
    return l;
}

static VatrNode *parse_relational(Parser *p) {
    VatrNode *l = parse_shift(p);
    if (!l) return NULL;
    while (check(p, VATR_TOK_LT) || check(p, VATR_TOK_GT) ||
           check(p, VATR_TOK_LE) || check(p, VATR_TOK_GE)) {
        VatrTokenKind op = cur_kind(p);
        advance(p);
        VatrNode *r = parse_shift(p);
        l = binary(p, l, op, r);
    }
    return l;
}

static VatrNode *parse_equality(Parser *p) {
    VatrNode *l = parse_relational(p);
    if (!l) return NULL;
    while (check(p, VATR_TOK_EQEQ) || check(p, VATR_TOK_NEQ)) {
        VatrTokenKind op = cur_kind(p);
        advance(p);
        VatrNode *r = parse_relational(p);
        l = binary(p, l, op, r);
    }
    return l;
}

static VatrNode *parse_bit_and(Parser *p) {
    VatrNode *l = parse_equality(p);
    if (!l) return NULL;
    while (check(p, VATR_TOK_AMP)) {
        advance(p);
        VatrNode *r = parse_equality(p);
        l = binary(p, l, VATR_TOK_AMP, r);
    }
    return l;
}

static VatrNode *parse_bit_xor(Parser *p) {
    VatrNode *l = parse_bit_and(p);
    if (!l) return NULL;
    while (check(p, VATR_TOK_CARET)) {
        advance(p);
        VatrNode *r = parse_bit_and(p);
        l = binary(p, l, VATR_TOK_CARET, r);
    }
    return l;
}

static VatrNode *parse_bit_or(Parser *p) {
    VatrNode *l = parse_bit_xor(p);
    if (!l) return NULL;
    while (check(p, VATR_TOK_PIPE)) {
        advance(p);
        VatrNode *r = parse_bit_xor(p);
        l = binary(p, l, VATR_TOK_PIPE, r);
    }
    return l;
}

static VatrNode *parse_logical_and(Parser *p) {
    VatrNode *l = parse_bit_or(p);
    if (!l) return NULL;
    while (check(p, VATR_TOK_ANDAND)) {
        advance(p);
        VatrNode *r = parse_bit_or(p);
        l = binary(p, l, VATR_TOK_ANDAND, r);
    }
    return l;
}

static VatrNode *parse_logical_or(Parser *p) {
    VatrNode *l = parse_logical_and(p);
    if (!l) return NULL;
    while (check(p, VATR_TOK_OROR)) {
        advance(p);
        VatrNode *r = parse_logical_and(p);
        l = binary(p, l, VATR_TOK_OROR, r);
    }
    return l;
}

static VatrNode *parse_assign(Parser *p) {
    VatrNode *lhs = parse_logical_or(p);
    if (!lhs) return NULL;
    if (accept(p, VATR_TOK_ASSIGN)) {
        VatrNode *rhs = parse_assign(p); /* right-associative */
        return binary(p, lhs, VATR_TOK_ASSIGN, rhs);
    }
    return lhs;
}

/* Max expression nesting depth. A deeply-nested input like "((((...))))" makes
 * the recursive-descent parser recurse once per paren; beyond this bound we
 * report an error instead of exhausting the host stack (a crash). */
#define VATR_PARSE_MAX_DEPTH 100

static VatrNode *parse_expr(Parser *p) {
    /* Depth guard: parse_expr is the entry to the whole expression grammar
     * (parse_assign -> ... -> parse_primary -> parse_expr for nested parens).
     * Counting here bounds the recursion regardless of which path recursed. */
    if (p->depth >= VATR_PARSE_MAX_DEPTH) {
        parse_error(p, cur(p), "expression nested too deeply");
        return NULL;
    }
    p->depth++;
    VatrNode *r = parse_assign(p);
    p->depth--;
    return r;
}

/* --- types ------------------------------------------------------------ */

static VatrNode *parse_type(Parser *p) {
    const VatrToken *t = cur(p);
    VatrNode *n = NULL;
    switch (cur_kind(p)) {
    case VATR_TOK_LBRACKET: {
        advance(p);
        n = new_node(p, VATR_NODE_TYPE_ARRAY, t);
        n->u.type_array.elem = parse_type(p);
        n->u.type_array.size = NULL;
        expect(p, VATR_TOK_SEMI);
        n->u.type_array.size = parse_expr(p);
        expect(p, VATR_TOK_RBRACKET);
        break;
    }
    case VATR_TOK_KW_VOID:
    case VATR_TOK_KW_INT:
    case VATR_TOK_KW_FLOAT:
    case VATR_TOK_IDENTIFIER: {
        /* `void`/`int`/`float` are keyword aliases for void/i32/f32; they are
         * stored as TYPE_IDENT so the type resolver maps the lexeme. */
        VatrToken id = *cur(p);
        advance(p);
        /* Scoped type reference: `module::TypeName` (an enum/struct imported
         * from a module). Stored as SCOPED_REF for the type resolver. */
        if (id.kind == VATR_TOK_IDENTIFIER && check(p, VATR_TOK_COLONCOLON)) {
            VatrNode *sn = new_node(p, VATR_NODE_SCOPED_REF, &id);
            VatrNode *pn = new_node(p, VATR_NODE_IDENT, &id);
            pn->u.ident.name = id;
            vatr_node_list_push(p->arena, &sn->u.scoped_ref.prefix, pn);
            while (accept(p, VATR_TOK_COLONCOLON)) {
                const VatrToken *seg = expect(p, VATR_TOK_IDENTIFIER);
                if (!seg) break;
                if (check(p, VATR_TOK_COLONCOLON)) {
                    VatrNode *qn = new_node(p, VATR_NODE_IDENT, seg);
                    qn->u.ident.name = *seg;
                    vatr_node_list_push(p->arena, &sn->u.scoped_ref.prefix, qn);
                    continue;
                }
                sn->u.scoped_ref.name = *seg;
                break;
            }
            sn->u.scoped_ref.has_args = 0;
            n = sn;
            break;
        }
        n = new_node(p, VATR_NODE_TYPE_IDENT, &id);
        n->u.type_ident.name = id;
        break;
    }
    default:
        parse_error(p, t, "type");
        synchronize(p);
        return NULL;
    }
    /* Postfix pointer: `float* x` / `float** x` / `byte* s`. Pointer types use
     * the suffix (C/Java) spelling only; the prefix spelling `*float x` is
     * rejected (there is no `*` case above). */
    while (check(p, VATR_TOK_STAR)) {
        const VatrToken *pt = cur(p);
        advance(p);
        VatrNode *ptr = new_node(p, VATR_NODE_TYPE_PTR, pt);
        ptr->u.type_ptr.pointee = n;
        n = ptr;
    }
    return n;
}

/* --- parameters ------------------------------------------------------- */

static void parse_params(Parser *p, VatrNodeList *list) {
    if (check(p, VATR_TOK_RPAREN)) return;
    do {
        const VatrToken *t = cur(p);
        VatrNode *type = parse_type(p);
        const VatrToken *name = expect(p, VATR_TOK_IDENTIFIER);
        VatrNode *n = new_node(p, VATR_NODE_PARAM, t);
        n->u.param.name = name ? *name : (VatrToken){0};
        n->u.param.type = type;
        vatr_node_list_push(p->arena, list, n);
    } while (accept(p, VATR_TOK_COMMA));
}

/* --- statements ------------------------------------------------------- */

/* Variable declaration: [const] (var | type) name [= init] ;
 * `var` infers the type from the initialiser; `const` makes it immutable. */
static VatrNode *parse_var_decl(Parser *p) {
    const VatrToken *t = cur(p);
    int is_const = accept(p, VATR_TOK_KW_CONST) != NULL;
    VatrNode *type = NULL;
    int is_var = 0;
    if (check(p, VATR_TOK_KW_VAR)) {
        is_var = 1;
        advance(p);
    } else {
        type = parse_type(p);
    }
    const VatrToken *name = expect(p, VATR_TOK_IDENTIFIER);
    VatrNode *n = new_node(p, VATR_NODE_LET, t);
    n->u.let.name = name ? *name : (VatrToken){0};
    n->u.let.is_const = is_const;
    n->u.let.type = type; /* NULL for `var` */
    n->u.let.init = NULL;
    if (accept(p, VATR_TOK_ASSIGN)) n->u.let.init = parse_expr(p);
    if (is_var && !n->u.let.init) {
        parse_error(p, t, "'var' requires an initialiser");
    }
    expect(p, VATR_TOK_SEMI);
    return n;
}

static VatrNode *parse_if(Parser *p) {
    const VatrToken *t = expect(p, VATR_TOK_KW_IF);
    if (!t) return NULL;
    VatrNode *n = new_node(p, VATR_NODE_IF, t);
    if (!expect(p, VATR_TOK_LPAREN)) return n;
    n->u.if_stmt.cond = parse_expr(p);
    expect(p, VATR_TOK_RPAREN);
    n->u.if_stmt.then_body = parse_block(p);
    n->u.if_stmt.else_body = NULL;
    if (accept(p, VATR_TOK_KW_ELSE)) {
        if (check(p, VATR_TOK_KW_IF)) n->u.if_stmt.else_body = parse_if(p);
        else n->u.if_stmt.else_body = parse_block(p);
    }
    return n;
}

static VatrNode *parse_while(Parser *p) {
    const VatrToken *t = expect(p, VATR_TOK_KW_WHILE);
    if (!t) return NULL;
    VatrNode *n = new_node(p, VATR_NODE_WHILE, t);
    if (!expect(p, VATR_TOK_LPAREN)) return n;
    n->u.while_stmt.cond = parse_expr(p);
    expect(p, VATR_TOK_RPAREN);
    n->u.while_stmt.body = parse_block(p);
    return n;
}

/* A statement beginning with `const`/`var`/a type keyword, or an identifier
 * that names a known type followed by a name/ptr/array, is a declaration. */
static int starts_decl(Parser *p) {
    switch (cur_kind(p)) {
    case VATR_TOK_KW_CONST:
    case VATR_TOK_KW_VAR:
    case VATR_TOK_KW_VOID:
    case VATR_TOK_KW_INT:
    case VATR_TOK_KW_FLOAT:
        return 1;
    case VATR_TOK_LBRACKET: /* `[T; N] name` array-typed declaration */
        return 1;
    case VATR_TOK_IDENTIFIER: {
        if (!parser_is_type_name(p, cur(p))) {
            /* Scoped type declaration `module::TypeName name` / `module::Enum::Variant x`
             * — the chain must be followed by a variable name, `*` or `[`. */
            if (peek_kind(p, 1) == VATR_TOK_COLONCOLON) {
                size_t j = 1;
                while (peek_kind(p, j) == VATR_TOK_COLONCOLON &&
                       peek_kind(p, j + 1) == VATR_TOK_IDENTIFIER) {
                    j += 2;
                }
                if (peek_kind(p, j - 1) != VATR_TOK_COLONCOLON && j >= 3) {
                    /* ended on an identifier; what follows decides */
                    VatrTokenKind k = peek_kind(p, j);
                    return k == VATR_TOK_IDENTIFIER || k == VATR_TOK_STAR ||
                           k == VATR_TOK_LBRACKET;
                }
            }
            return 0;
        }
        VatrTokenKind k1 = peek_kind(p, 1);
        return k1 == VATR_TOK_IDENTIFIER || k1 == VATR_TOK_STAR ||
               k1 == VATR_TOK_LBRACKET;
    }
    default:
        return 0;
    }
}

static VatrNode *parse_for(Parser *p) {
    const VatrToken *t = expect(p, VATR_TOK_KW_FOR);
    if (!t) return NULL;
    VatrNode *n = new_node(p, VATR_NODE_FOR, t);
    n->u.for_stmt.init = NULL;
    n->u.for_stmt.cond = NULL;
    n->u.for_stmt.step = NULL;
    if (!expect(p, VATR_TOK_LPAREN)) return n;
    if (starts_decl(p)) {
        n->u.for_stmt.init = parse_var_decl(p); /* consumes ';' */
    } else if (!check(p, VATR_TOK_SEMI)) {
        n->u.for_stmt.init = parse_expr(p);
        expect(p, VATR_TOK_SEMI);
    }
    if (!check(p, VATR_TOK_SEMI)) n->u.for_stmt.cond = parse_expr(p);
    expect(p, VATR_TOK_SEMI);
    if (!check(p, VATR_TOK_RPAREN)) n->u.for_stmt.step = parse_expr(p);
    expect(p, VATR_TOK_RPAREN);
    n->u.for_stmt.body = parse_block(p);
    return n;
}

static VatrNode *parse_return(Parser *p) {
    const VatrToken *t = expect(p, VATR_TOK_KW_RETURN);
    if (!t) return NULL;
    VatrNode *n = new_node(p, VATR_NODE_RETURN, t);
    n->u.ret.value = NULL;
    if (!check(p, VATR_TOK_SEMI)) n->u.ret.value = parse_expr(p);
    expect(p, VATR_TOK_SEMI);
    return n;
}

static VatrNode *parse_parallel_for(Parser *p) {
    const VatrToken *t = expect(p, VATR_TOK_KW_PARALLEL_FOR);
    if (!t) return NULL;
    VatrNode *n = new_node(p, VATR_NODE_PARALLEL_FOR, t);
    const VatrToken *var = expect(p, VATR_TOK_IDENTIFIER);
    n->u.parallel_for.var = var ? *var : (VatrToken){0};
    n->u.parallel_for.start = NULL;
    n->u.parallel_for.end = NULL;
    if (check(p, VATR_TOK_IDENTIFIER) && is_lexeme(cur(p), "in")) {
        advance(p);
    } else {
        parse_error(p, cur(p), "'in'");
        synchronize(p);
    }
    n->u.parallel_for.start = parse_expr(p);
    expect(p, VATR_TOK_DOTDOT);
    n->u.parallel_for.end = parse_expr(p);
    n->u.parallel_for.body = parse_block(p);
    return n;
}

static VatrNode *parse_expr_stmt(Parser *p) {
    const VatrToken *t = cur(p);
    VatrNode *expr = parse_expr(p);
    if (!expr) {
        synchronize(p);
        return NULL;
    }
    VatrNode *n = new_node(p, VATR_NODE_EXPR_STMT, t);
    n->u.expr_stmt.expr = expr;
    expect(p, VATR_TOK_SEMI);
    return n;
}

static VatrNode *parse_stmt(Parser *p) {
    switch (cur_kind(p)) {
    case VATR_TOK_KW_IF: return parse_if(p);
    case VATR_TOK_KW_WHILE: return parse_while(p);
    case VATR_TOK_KW_FOR: return parse_for(p);
    case VATR_TOK_KW_BREAK:
    case VATR_TOK_KW_CONTINUE: {
        const VatrToken *t = cur(p);
        VatrNode *n = new_node(p, cur_kind(p) == VATR_TOK_KW_BREAK
                                       ? VATR_NODE_BREAK
                                       : VATR_NODE_CONTINUE, t);
        advance(p);
        expect(p, VATR_TOK_SEMI);
        return n;
    }
    case VATR_TOK_KW_RETURN: return parse_return(p);
    case VATR_TOK_KW_PARALLEL_FOR: return parse_parallel_for(p);
    case VATR_TOK_KW_MATCH: return parse_match(p);
    case VATR_TOK_LBRACE: return parse_block(p);
    case VATR_TOK_SEMI: advance(p); return NULL;
    default:
        if (starts_decl(p)) return parse_var_decl(p);
        return parse_expr_stmt(p);
    }
}

static VatrNode *parse_block(Parser *p) {
    const VatrToken *t = cur(p);
    VatrNode *n = new_node(p, VATR_NODE_BLOCK, t);
    if (!expect(p, VATR_TOK_LBRACE)) return n;
    while (cur_kind(p) != VATR_TOK_RBRACE && cur_kind(p) != VATR_TOK_EOF) {
        size_t before = p->pos;
        VatrNode *s = parse_stmt(p);
        if (s) vatr_node_list_push(p->arena, &n->u.block.stmts, s);
        if (p->pos == before) advance(p); /* guarantee progress */
    }
    expect(p, VATR_TOK_RBRACE);
    return n;
}

/* --- struct ----------------------------------------------------------- */

static void parse_layout(Parser *p, VatrStructNode *st) {
    st->has_layout = 1;
    st->layout.has_align = 0;
    st->layout.has_pack = 0;
    if (!expect(p, VATR_TOK_LPAREN)) return;
    while (cur_kind(p) != VATR_TOK_RPAREN && cur_kind(p) != VATR_TOK_EOF) {
        if (accept(p, VATR_TOK_KW_ALIGN)) {
            if (accept(p, VATR_TOK_ASSIGN)) {
                st->layout.has_align = 1;
                st->layout.align = expr_to_u64(parse_expr(p));
            } else {
                parse_error(p, cur(p), "'=' after align");
                synchronize(p);
            }
        } else if (accept(p, VATR_TOK_KW_PACK)) {
            if (accept(p, VATR_TOK_ASSIGN)) {
                st->layout.has_pack = 1;
                st->layout.pack = expr_to_u64(parse_expr(p));
            } else {
                parse_error(p, cur(p), "'=' after pack");
                synchronize(p);
            }
        } else {
            parse_error(p, cur(p), "align or pack in layout");
            synchronize(p);
        }
        if (!accept(p, VATR_TOK_COMMA)) break;
    }
    expect(p, VATR_TOK_RPAREN);
}

static VatrNode *parse_struct_field(Parser *p) {
    const VatrToken *t = cur(p);
    /* cache_line_pad <int> ; -- recognised by lexeme in struct body */
    if (cur_kind(p) == VATR_TOK_IDENTIFIER &&
        is_lexeme(cur(p), "cache_line_pad") &&
        peek_kind(p, 1) == VATR_TOK_INTEGER) {
        advance(p);
        VatrNode *bytes_expr = parse_expr(p);
        VatrNode *n = new_node(p, VATR_NODE_CACHE_PAD, t);
        n->u.cache_pad.bytes = expr_to_u64(bytes_expr);
        expect(p, VATR_TOK_SEMI);
        return n;
    }
    VatrAccess access = VATR_ACCESS_PUBLIC;
    if (check(p, VATR_TOK_KW_PUBLIC)) { access = VATR_ACCESS_PUBLIC; advance(p); }
    else if (check(p, VATR_TOK_KW_PRIVATE)) { access = VATR_ACCESS_PRIVATE; advance(p); }
    VatrNode *type = parse_type(p);
    const VatrToken *name = expect(p, VATR_TOK_IDENTIFIER);
    VatrNode *n = new_node(p, VATR_NODE_STRUCT_FIELD, t);
    n->u.struct_field.name = name ? *name : (VatrToken){0};
    n->u.struct_field.type = type;
    n->u.struct_field.access = access;
    expect(p, VATR_TOK_SEMI);
    return n;
}

static VatrNode *parse_struct(Parser *p) {
    const VatrToken *t = expect(p, VATR_TOK_KW_STRUCT);
    if (!t) return NULL;
    const VatrToken *name = expect(p, VATR_TOK_IDENTIFIER);
    VatrNode *n = new_node(p, VATR_NODE_STRUCT, t);
    n->u.strukt.name = name ? *name : (VatrToken){0};
    if (name) parser_add_type_name(p, name);
    n->u.strukt.has_layout = 0;
    if (accept(p, VATR_TOK_KW_LAYOUT)) {
        parse_layout(p, &n->u.strukt);
    }
    if (expect(p, VATR_TOK_LBRACE)) {
        while (cur_kind(p) != VATR_TOK_RBRACE && cur_kind(p) != VATR_TOK_EOF) {
            size_t before = p->pos;
            VatrNode *f = parse_struct_field(p);
            if (f) vatr_node_list_push(p->arena, &n->u.strukt.fields, f);
            if (p->pos == before) advance(p); /* guarantee progress */
        }
        expect(p, VATR_TOK_RBRACE);
    }
    return n;
}

/* --- items ------------------------------------------------------------ */

static VatrNode *parse_func(Parser *p) {
    const VatrToken *t = cur(p);
    VatrAccess access = VATR_ACCESS_PUBLIC;
    if (check(p, VATR_TOK_KW_PUBLIC)) { advance(p); }
    else if (check(p, VATR_TOK_KW_PRIVATE)) { access = VATR_ACCESS_PRIVATE; advance(p); }
    VatrNode *ret_type = parse_type(p);
    const VatrToken *name = expect(p, VATR_TOK_IDENTIFIER);
    VatrNode *n = new_node(p, VATR_NODE_FUNC, t);
    n->u.func.name = name ? *name : (VatrToken){0};
    n->u.func.ret_type = ret_type;
    n->u.func.access = access;
    n->u.func.body = NULL;
    n->u.func.is_extern = 0;
    if (!expect(p, VATR_TOK_LPAREN)) return n;
    parse_params(p, &n->u.func.params);
    expect(p, VATR_TOK_RPAREN);
    n->u.func.body = parse_block(p);
    return n;
}

/* `extern [public|private] ret_type name(params);` -- a foreign function
 * declaration with no body. The symbol is resolved by the backend (libc
 * function in AOT, a registered native in the VM). */
static VatrNode *parse_extern(Parser *p) {
    const VatrToken *t = expect(p, VATR_TOK_KW_EXTERN);
    if (!t) return NULL;
    VatrAccess access = VATR_ACCESS_PUBLIC;
    if (check(p, VATR_TOK_KW_PUBLIC)) { advance(p); }
    else if (check(p, VATR_TOK_KW_PRIVATE)) { access = VATR_ACCESS_PRIVATE; advance(p); }
    VatrNode *ret_type = parse_type(p);
    const VatrToken *name = expect(p, VATR_TOK_IDENTIFIER);
    VatrNode *n = new_node(p, VATR_NODE_FUNC, t);
    n->u.func.name = name ? *name : (VatrToken){0};
    n->u.func.ret_type = ret_type;
    n->u.func.access = access;
    n->u.func.body = NULL;
    n->u.func.is_extern = 1;
    if (!expect(p, VATR_TOK_LPAREN)) return n;
    parse_params(p, &n->u.func.params);
    expect(p, VATR_TOK_RPAREN);
    expect(p, VATR_TOK_SEMI); /* declaration ends with `;`, no body */
    return n;
}

static VatrNode *parse_kernel(Parser *p) {
    VatrAccess access = VATR_ACCESS_PUBLIC;
    if (check(p, VATR_TOK_KW_PUBLIC)) { advance(p); }
    else if (check(p, VATR_TOK_KW_PRIVATE)) { access = VATR_ACCESS_PRIVATE; advance(p); }
    const VatrToken *t = expect(p, VATR_TOK_KW_KERNEL);
    if (!t) return NULL;
    const VatrToken *name = expect(p, VATR_TOK_IDENTIFIER);
    VatrNode *n = new_node(p, VATR_NODE_KERNEL, t);
    n->u.kernel.name = name ? *name : (VatrToken){0};
    n->u.kernel.access = access;
    n->u.kernel.body = NULL;
    if (!expect(p, VATR_TOK_LPAREN)) return n;
    parse_params(p, &n->u.kernel.params);
    expect(p, VATR_TOK_RPAREN);
    n->u.kernel.body = parse_block(p);
    return n;
}

static VatrNode *parse_match_arm(Parser *p) {
    const VatrToken *t = cur(p);
    VatrNode *arm = new_node(p, VATR_NODE_MATCH_ARM, t);
    if (check(p, VATR_TOK_IDENTIFIER) && is_lexeme(cur(p), "_")) {
        /* wildcard arm: `_ => { ... }` */
        advance(p);
        arm->u.match_arm.is_wildcard = 1;
    } else if (check(p, VATR_TOK_IDENTIFIER)) {
        /* `Enum::Variant(b0, b1, ...) => { ... }` or, for an imported enum,
         * `module::Enum::Variant(b0, ...) => { ... }`. */
        const VatrToken *en = expect(p, VATR_TOK_IDENTIFIER);
        arm->u.match_arm.enum_name = *en;
        if (!expect(p, VATR_TOK_COLONCOLON)) { synchronize(p); return arm; }
        if (check(p, VATR_TOK_IDENTIFIER) && peek_kind(p, 1) == VATR_TOK_COLONCOLON) {
            /* third component: the first was a module alias */
            arm->u.match_arm.module = *en;
            const VatrToken *en2 = expect(p, VATR_TOK_IDENTIFIER);
            arm->u.match_arm.enum_name = en2 ? *en2 : (VatrToken){0};
            expect(p, VATR_TOK_COLONCOLON);
        }
        const VatrToken *vn = expect(p, VATR_TOK_IDENTIFIER);
        arm->u.match_arm.variant_name = vn ? *vn : (VatrToken){0};
        if (accept(p, VATR_TOK_LPAREN)) {
            if (!check(p, VATR_TOK_RPAREN)) {
                do {
                    const VatrToken *bt = expect(p, VATR_TOK_IDENTIFIER);
                    if (bt) {
                        VatrNode *b = new_node(p, VATR_NODE_IDENT, bt);
                        b->u.ident.name = *bt;
                        vatr_node_list_push(p->arena, &arm->u.match_arm.bindings, b);
                    }
                } while (accept(p, VATR_TOK_COMMA));
            }
            expect(p, VATR_TOK_RPAREN);
        }
    } else {
        parse_error(p, t, "expected a match arm pattern");
        synchronize(p);
        return arm;
    }
    if (!expect(p, VATR_TOK_FATARROW)) { synchronize(p); return arm; }
    arm->u.match_arm.body = parse_block(p);
    return arm;
}

/* `match (subject) { Enum::Variant(a, b) => { ... } _ => { ... } }` -- arms are
 * newline-separated (no required separators). */
static VatrNode *parse_match(Parser *p) {
    const VatrToken *t = expect(p, VATR_TOK_KW_MATCH);
    if (!t) return NULL;
    VatrNode *n = new_node(p, VATR_NODE_MATCH, t);
    if (!expect(p, VATR_TOK_LPAREN)) return n;
    n->u.match.subject = parse_expr(p);
    expect(p, VATR_TOK_RPAREN);
    if (!expect(p, VATR_TOK_LBRACE)) return n;
    while (cur_kind(p) != VATR_TOK_RBRACE && cur_kind(p) != VATR_TOK_EOF) {
        size_t before = p->pos;
        VatrNode *arm = parse_match_arm(p);
        if (arm) vatr_node_list_push(p->arena, &n->u.match.arms, arm);
        if (p->pos == before) advance(p); /* guarantee progress */
    }
    expect(p, VATR_TOK_RBRACE);
    return n;
}

/* `enum Name { VARIANT(type0, type1), OTHER }` -- tagged-union declaration. */
static VatrNode *parse_enum(Parser *p) {
    const VatrToken *t = expect(p, VATR_TOK_KW_ENUM);
    if (!t) return NULL;
    const VatrToken *name = expect(p, VATR_TOK_IDENTIFIER);
    VatrNode *n = new_node(p, VATR_NODE_ENUM_DECL, t);
    n->u.enum_decl.name = name ? *name : (VatrToken){0};
    if (name) parser_add_type_name(p, name); /* an enum is a type */
    if (!expect(p, VATR_TOK_LBRACE)) return n;
    while (cur_kind(p) != VATR_TOK_RBRACE && cur_kind(p) != VATR_TOK_EOF) {
        const VatrToken *vt = cur(p);
        VatrNode *v = new_node(p, VATR_NODE_ENUM_VARIANT, vt);
        /* expect() can return NULL on a malformed enum (e.g. `enum E { , }`).
         * Dereferencing it unconditionally would crash the compiler, so guard
         * and fall back to an empty token (the parse error is already recorded
         * by expect). */
        const VatrToken *vname = expect(p, VATR_TOK_IDENTIFIER);
        v->u.enum_variant.name = vname ? *vname : (VatrToken){0};
        v->u.enum_variant.payloads.count = 0;
        v->u.enum_variant.payloads.cap = 0;
        v->u.enum_variant.payloads.items = NULL;
        if (accept(p, VATR_TOK_LPAREN)) {
            if (!check(p, VATR_TOK_RPAREN)) {
                do {
                    VatrNode *pt = parse_type(p);
                    if (pt) vatr_node_list_push(p->arena, &v->u.enum_variant.payloads, pt);
                } while (accept(p, VATR_TOK_COMMA));
            }
            expect(p, VATR_TOK_RPAREN);
        }
        vatr_node_list_push(p->arena, &n->u.enum_decl.variants, v);
        if (!accept(p, VATR_TOK_COMMA)) break;
    }
    expect(p, VATR_TOK_RBRACE);
    return n;
}

static VatrNode *parse_use(Parser *p) {
    const VatrToken *t = expect(p, VATR_TOK_KW_USE);
    if (!t) return NULL;
    VatrNode *n = new_node(p, VATR_NODE_USE, t);
    if (check(p, VATR_TOK_STRING)) {
        /* `use "path/to/file.vatr";` */
        const VatrToken *s = cur(p);
        advance(p);
        n->u.use.path = *s;
        n->u.use.is_builtin = 0;
    } else if (check(p, VATR_TOK_LT)) {
        /* `use <stdio>;` system module */
        advance(p);
        const VatrToken *nm = expect(p, VATR_TOK_IDENTIFIER);
        n->u.use.path = nm ? *nm : (VatrToken){0};
        n->u.use.is_builtin = 1;
        expect(p, VATR_TOK_GT);
    } else if (check(p, VATR_TOK_IDENTIFIER)) {
        /* `use stdio;` bare system module */
        const VatrToken *nm = cur(p);
        advance(p);
        n->u.use.path = *nm;
        n->u.use.is_builtin = 1;
    } else {
        parse_error(p, cur(p), "expected a module path (\"path\" or <name>)");
        synchronize(p);
        return n;
    }
    if (accept(p, VATR_TOK_KW_AS)) {
        const VatrToken *al = expect(p, VATR_TOK_IDENTIFIER);
        n->u.use.alias = al ? *al : (VatrToken){0};
    }
    expect(p, VATR_TOK_SEMI);
    return n;
}

static VatrNode *parse_item(Parser *p) {
    switch (cur_kind(p)) {
    case VATR_TOK_KW_STRUCT: return parse_struct(p);
    case VATR_TOK_KW_ENUM: return parse_enum(p);
    case VATR_TOK_KW_KERNEL: return parse_kernel(p);
    case VATR_TOK_KW_EXTERN: return parse_extern(p);
    case VATR_TOK_KW_USE: return parse_use(p);
    case VATR_TOK_KW_PUBLIC:
    case VATR_TOK_KW_PRIVATE:
        if (peek_kind(p, 1) == VATR_TOK_KW_KERNEL) return parse_kernel(p);
        return parse_func(p);
    default:
        /* Anything else at top level is a function declaration. */
        return parse_func(p);
    }
}

static VatrNode *parse_program(Parser *p) {
    const VatrToken *t = cur(p);
    VatrNode *prog = new_node(p, VATR_NODE_PROGRAM, t);
    while (cur_kind(p) != VATR_TOK_EOF) {
        if (accept(p, VATR_TOK_SEMI)) continue;
        size_t before = p->pos;
        VatrNode *item = parse_item(p);
        if (item) vatr_node_list_push(p->arena, &prog->u.program.items, item);
        if (p->pos == before) advance(p); /* guarantee progress */
    }
    return prog;
}

/* --- entry point ------------------------------------------------------ */

VatrParseResult vatr_parse(const VatrToken *tokens, size_t token_count,
                           VatrArena *arena) {
    VatrParseResult res;
    res.program = NULL;
    res.errors = NULL;
    res.error_count = 0;
    res.arena = arena;

    Parser p;
    p.toks = tokens;
    p.count = token_count;
    p.pos = 0;
    p.arena = arena;
    p.errors = NULL;
    p.error_count = 0;
    p.error_cap = 0;
    p.fatal = 0;
    p.depth = 0;
    p.type_names = NULL;
    p.type_name_count = 0;
    p.type_name_cap = 0;

    prescan_struct_names(&p);
    res.program = parse_program(&p);
    res.errors = p.errors;
    res.error_count = p.error_count;
    return res;
}
