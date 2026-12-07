#include "vatr_type.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ======================================================================= */
/* Diagnostics (errors + warnings as growable arena arrays)               */
/* ======================================================================= */

typedef struct TypeChecker TC;
struct TypeChecker {
    VatrArena *arena;

    VatrError *errors;
    size_t error_count;
    size_t error_cap;

    VatrError *warnings;
    size_t warning_count;
    size_t warning_cap;

    VatrStructDef **structs;
    size_t struct_count;
    size_t struct_cap;

    VatrEnumDef **enums;
    size_t enum_count;
    size_t enum_cap;

    VatrFuncSig *funcs;
    size_t func_count;
    size_t func_cap;

    const VatrModuleRegistry *modules; /* `use` imports; NULL for one file */
    int relax_types; /* --relax-types: allow implicit non-literal widening */
    int loop_depth;  /* >0 while checking inside a while/for body */
};

static void *grow(TC *tc, void *old, size_t old_n, size_t new_cap,
                  size_t esize) {
    void *na = vatr_arena_alloc(tc->arena, new_cap * esize);
    if (na && old_n) memcpy(na, old, old_n * esize);
    return na;
}

static void diag(TC *tc, VatrError **arr, size_t *count, size_t *cap,
                 VatrErrorKind kind, uint32_t line, uint32_t col,
                 const char *fmt, ...) {
    if (*count == *cap) {
        size_t nc = *cap ? *cap * 2 : 16;
        *arr = (VatrError *)grow(tc, *arr, *count, nc, sizeof(VatrError));
        *cap = nc;
    }
    VatrError *e = &(*arr)[(*count)++];
    e->kind = kind;
    e->line = line;
    e->col = col;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->message, sizeof(e->message), fmt, ap);
    va_end(ap);
}

static void type_error(TC *tc, const VatrNode *n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char msg[256];
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    diag(tc, &tc->errors, &tc->error_count, &tc->error_cap, VATR_ERR_TYPE,
         n ? n->line : 0, n ? n->col : 0, "%s", msg);
}

static void cache_warning(TC *tc, const VatrNode *n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char msg[256];
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    diag(tc, &tc->warnings, &tc->warning_count, &tc->warning_cap,
         VATR_WARN_CACHE_LINE, n ? n->line : 0, n ? n->col : 0, "%s", msg);
}

/* ======================================================================= */
/* Small helpers                                                          */
/* ======================================================================= */

static int is_lexeme(const VatrToken *t, const char *s) {
    size_t n = strlen(s);
    return t->length == n && memcmp(t->start, s, n) == 0;
}

static int tok_eq(const VatrToken *a, const VatrToken *b) {
    return a->length == b->length && memcmp(a->start, b->start, a->length) == 0;
}

static int is_pow2(uint64_t v) { return v != 0 && (v & (v - 1)) == 0; }

static size_t round_up(size_t v, size_t a) {
    if (a <= 1) return v;
    return (v + a - 1) & ~(a - 1);
}

/* ======================================================================= */
/* Number lexeme parsing (array sizes, cache_line_pad, int literal types)  */
/* ======================================================================= */

static int is_digit_base(char c, int base) {
    if (c >= '0' && c <= '9') return c - '0' < base;
    if (base == 16) {
        if (c >= 'a' && c <= 'f') return 1;
        if (c >= 'A' && c <= 'F') return 1;
    }
    return 0;
}

/* Return the length of the digit run starting at tok->start, honouring 0x. */
static size_t digit_run(const VatrToken *t, int *base_out) {
    const char *s = t->start;
    size_t n = t->length;
    size_t i = 0;
    int base = 10;
    if (n > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        i = 2;
    }
    size_t digits = 0;
    while (i < n && is_digit_base(s[i], base)) {
        i++;
        digits++;
    }
    *base_out = base;
    return i; /* position just past digits */
}

static uint64_t tok_to_u64(const VatrToken *t) {
    int base = 10;
    size_t end = digit_run(t, &base);
    char buf[64];
    size_t dlen = end;
    if (dlen > 63) dlen = 63;
    memcpy(buf, t->start, dlen);
    buf[dlen] = '\0';
    unsigned long long v = strtoull(buf, NULL, base);
    return (uint64_t)v;
}

/* ======================================================================= */
/* Type construction / interning                                           */
/* ======================================================================= */

static VatrType *mk_type(TC *tc, VatrTypeKind kind, size_t size,
                         size_t align) {
    VatrType *t = (VatrType *)vatr_arena_calloc(tc->arena, 1, sizeof(VatrType));
    t->kind = kind;
    t->size = size;
    t->align = align;
    return t;
}

static int is_int_kind(VatrTypeKind k) {
    return k == VATR_TYPE_I8 || k == VATR_TYPE_I16 || k == VATR_TYPE_I32 ||
           k == VATR_TYPE_I64 || k == VATR_TYPE_U8 || k == VATR_TYPE_U16 ||
           k == VATR_TYPE_U32 || k == VATR_TYPE_U64 || k == VATR_TYPE_ISIZE ||
           k == VATR_TYPE_USIZE;
}

static int is_float_kind(VatrTypeKind k) {
    return k == VATR_TYPE_F32 || k == VATR_TYPE_F64;
}

static int is_numeric(VatrTypeKind k) {
    return is_int_kind(k) || is_float_kind(k);
}

static int is_literal(const VatrNode *n) {
    return n && (n->kind == VATR_NODE_INT_LIT || n->kind == VATR_NODE_FLOAT_LIT);
}

static int types_equal(const VatrType *a, const VatrType *b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    if (a->kind != b->kind) return 0;
    switch (a->kind) {
    case VATR_TYPE_PTR:
    case VATR_TYPE_ARRAY:
        return types_equal(a->elem, b->elem) && a->array_len == b->array_len;
    case VATR_TYPE_STRUCT:
        return a->struct_def == b->struct_def;
    case VATR_TYPE_ENUM:
        return a->enum_def == b->enum_def;
    default:
        return 1;
    }
}

/* Look up a struct def by name (linear; programs are small). */
static VatrStructDef *find_struct(TC *tc, const VatrToken *name) {
    for (size_t i = 0; i < tc->struct_count; i++) {
        if (tok_eq(&tc->structs[i]->name, name)) return tc->structs[i];
    }
    return NULL;
}

/* Look up an enum def by name. */
static VatrEnumDef *find_enum(TC *tc, const VatrToken *name) {
    for (size_t i = 0; i < tc->enum_count; i++) {
        if (tok_eq(&tc->enums[i]->name, name)) return tc->enums[i];
    }
    return NULL;
}

/* Find the variant index (its tag value) of `variant` within `edef`. Returns
 * (size_t)-1 when the variant does not belong to the enum. */
static size_t enum_variant_tag(VatrEnumDef *edef, const VatrToken *variant) {
    for (size_t i = 0; i < edef->variant_count; i++) {
        if (tok_eq(&edef->variants[i].name, variant)) return i;
    }
    return (size_t)-1;
}

static VatrFuncSig *find_func(TC *tc, const VatrToken *name) {
    for (size_t i = 0; i < tc->func_count; i++) {
        if (tok_eq(&tc->funcs[i].name, name)) return &tc->funcs[i];
    }
    return NULL;
}

/* --- module registry lookups ------------------------------------------- */

/* Look up an imported module entry by its `as` alias. */
static const VatrModuleEntry *find_module(TC *tc, const VatrToken *alias) {
    if (!tc->modules) return NULL;
    for (size_t i = 0; i < tc->modules->count; i++) {
        if (tok_eq(&tc->modules->entries[i].alias, alias))
            return &tc->modules->entries[i];
    }
    return NULL;
}

static int module_has(const VatrToken *arr, size_t n, const VatrToken *name) {
    for (size_t i = 0; i < n; i++) if (tok_eq(&arr[i], name)) return 1;
    return 0;
}

static int module_exports_func(const VatrModuleEntry *m, const VatrToken *n) {
    return module_has(m->exports.funcs, m->exports.n_funcs, n);
}
static int module_exports_enum(const VatrModuleEntry *m, const VatrToken *n) {
    return module_has(m->exports.enums, m->exports.n_enums, n);
}
static int module_exports_struct(const VatrModuleEntry *m, const VatrToken *n) {
    return module_has(m->exports.structs, m->exports.n_structs, n);
}

/* Build the mangled token `m->prefix + name` (arena-allocated). */
static VatrToken mangle_tok(TC *tc, const VatrModuleEntry *m,
                            const VatrToken *name) {
    size_t pl = strlen(m->prefix), nl = name->length;
    char *buf = (char *)vatr_arena_alloc(tc->arena, pl + nl + 1);
    if (!buf) return *name;
    memcpy(buf, m->prefix, pl);
    memcpy(buf + pl, name->start, nl);
    buf[pl + nl] = '\0';
    VatrToken t = *name;
    t.start = buf;
    t.length = (uint32_t)(pl + nl);
    t.str_value = NULL;
    t.str_length = 0;
    return t;
}

/* Find a struct/enum type exported by a module, or NULL. */
static VatrType *module_type(TC *tc, const VatrModuleEntry *m,
                             const VatrToken *name) {
    VatrToken mangled = mangle_tok(tc, m, name);
    if (module_exports_struct(m, name)) {
        VatrStructDef *sd = find_struct(tc, &mangled);
        if (sd) return sd->self_type;
    }
    if (module_exports_enum(m, name)) {
        VatrEnumDef *ed = find_enum(tc, &mangled);
        if (ed) return ed->self_type;
    }
    return NULL;
}

static VatrType *resolve_type(TC *tc, const VatrNode *node);

/* Resolve a primitive type name, or NULL if it is not a primitive. */
static VatrType *primitive_type(TC *tc, const VatrToken *name) {
    struct { const char *n; VatrTypeKind k; size_t s; } prim[] = {
        {"void", VATR_TYPE_VOID, 0},  {"bool", VATR_TYPE_BOOL, 1},
        {"i8", VATR_TYPE_I8, 1},      {"u8", VATR_TYPE_U8, 1},
        {"i16", VATR_TYPE_I16, 2},    {"u16", VATR_TYPE_U16, 2},
        {"i32", VATR_TYPE_I32, 4},    {"u32", VATR_TYPE_U32, 4},
        {"i64", VATR_TYPE_I64, 8},    {"u64", VATR_TYPE_U64, 8},
        {"isize", VATR_TYPE_ISIZE, 8},{"usize", VATR_TYPE_USIZE, 8},
        {"f32", VATR_TYPE_F32, 4},    {"f64", VATR_TYPE_F64, 8},
        /* aliases: int->i32, float->f32 */
        {"int", VATR_TYPE_I32, 4},    {"float", VATR_TYPE_F32, 4},
        {"byte", VATR_TYPE_U8, 1},    /* byte is an alias for u8 */
    };
    for (size_t i = 0; i < sizeof(prim) / sizeof(prim[0]); i++) {
        if (is_lexeme(name, prim[i].n)) {
            return mk_type(tc, prim[i].k, prim[i].s, prim[i].s);
        }
    }
    return NULL;
}

static VatrType *resolve_type(TC *tc, const VatrNode *node) {
    if (!node) return NULL;
    switch (node->kind) {
    case VATR_NODE_TYPE_IDENT: {
        const VatrToken *nm = &node->u.type_ident.name;
        VatrType *p = primitive_type(tc, nm);
        if (p) return p;
        VatrStructDef *d = find_struct(tc, nm);
        if (d) return d->self_type;
        VatrEnumDef *e = find_enum(tc, nm);
        if (e) return e->self_type;
        type_error(tc, node, "unknown type '%.*s'", (int)nm->length, nm->start);
        return mk_type(tc, VATR_TYPE_INVALID, 0, 1);
    }
    case VATR_NODE_TYPE_PTR: {
        VatrType *pointee = resolve_type(tc, node->u.type_ptr.pointee);
        VatrType *t = mk_type(tc, VATR_TYPE_PTR, sizeof(void *), sizeof(void *));
        t->elem = pointee;
        return t;
    }
    case VATR_NODE_TYPE_ARRAY: {
        VatrType *elem = resolve_type(tc, node->u.type_array.elem);
        /* The array length is read from the size node's int-lit token. The size
         * node may be NULL (e.g. `[i32; ]`) or a non-int expression such as
         * `m::N` (SCOPED_REF). Reading u.int_lit.tok on the wrong node kind
         * would alias a different union member and yield a bogus pointer, so
         * validate both the presence and the kind before reading. */
        const VatrNode *sznode = node->u.type_array.size;
        uint64_t len = 0;
        if (!sznode) {
            type_error(tc, node, "array type missing length");
        } else if (sznode->kind != VATR_NODE_INT_LIT) {
            type_error(tc, node, "array length must be an integer literal");
        } else {
            len = tok_to_u64(&sznode->u.int_lit.tok);
        }
        VatrType *t = mk_type(tc, VATR_TYPE_ARRAY, 0, elem ? elem->align : 1);
        t->elem = elem;
        t->array_len = (size_t)len;
        if (elem) t->size = elem->size * (size_t)len;
        return t;
    }
    case VATR_NODE_SCOPED_REF: {
        /* `module::TypeName` -- a struct/enum type imported from a module. */
        const VatrNodeList *pre = &node->u.scoped_ref.prefix;
        if (pre->count != 1) {
            type_error(tc, node, "invalid scoped type reference");
            return mk_type(tc, VATR_TYPE_INVALID, 0, 1);
        }
        const VatrToken *mod = &pre->items[0]->u.ident.name;
        const VatrToken *name = &node->u.scoped_ref.name;
        const VatrModuleEntry *m = find_module(tc, mod);
        if (!m) {
            type_error(tc, node, "unknown module '%.*s'",
                       (int)mod->length, mod->start);
            return mk_type(tc, VATR_TYPE_INVALID, 0, 1);
        }
        VatrType *t = module_type(tc, m, name);
        if (!t) {
            type_error(tc, node, "module '%.*s' has no exported type '%.*s'",
                       (int)mod->length, mod->start,
                       (int)name->length, name->start);
            return mk_type(tc, VATR_TYPE_INVALID, 0, 1);
        }
        return t;
    }
    default:
        type_error(tc, node, "expected a type, found %s",
                   vatr_node_kind_name(node->kind));
        return mk_type(tc, VATR_TYPE_INVALID, 0, 1);
    }
}

/* ======================================================================= */
/* Struct layout computation                                               */
/* ======================================================================= */

/*
 * Validate a layout annotation. Returns 0 if invalid (an error is emitted).
 */
static int validate_layout(TC *tc, const VatrNode *struct_node,
                           const VatrLayout *layout) {
    if (layout->has_align) {
        if (layout->align < 1 || layout->align > 4096 ||
            !is_pow2(layout->align)) {
            type_error(tc, struct_node,
                       "align must be a power of two in [1, 4096], got %llu",
                       (unsigned long long)layout->align);
            return 0;
        }
    }
    if (layout->has_pack) {
        switch (layout->pack) {
        case 1: case 2: case 4: case 8: case 16: break;
        default:
            type_error(tc, struct_node,
                       "pack must be one of 1,2,4,8,16, got %llu",
                       (unsigned long long)layout->pack);
            return 0;
        }
    }
    if (layout->has_align && layout->has_pack) {
        if (layout->align < layout->pack) {
            type_error(tc, struct_node,
                       "align (%llu) must be >= pack (%llu)",
                       (unsigned long long)layout->align,
                       (unsigned long long)layout->pack);
            return 0;
        }
    }
    return 1;
}

static void compute_layout(TC *tc, const VatrNode *struct_node,
                           VatrStructDef *def) {
    const VatrLayout *layout = &struct_node->u.strukt.layout;
    uint64_t eff_pack = layout->has_pack ? layout->pack : 0; /* 0 = unlimited */
    size_t offset = 0;
    size_t max_eff_align = 1;
    size_t field_idx = 0;

    const VatrNodeList *body = &struct_node->u.strukt.fields;
    for (size_t i = 0; i < body->count; i++) {
        const VatrNode *el = body->items[i];
        if (el->kind == VATR_NODE_CACHE_PAD) {
            offset += (size_t)el->u.cache_pad.bytes;
            continue;
        }
        if (el->kind != VATR_NODE_STRUCT_FIELD) continue;

        VatrType *ft = resolve_type(tc, el->u.struct_field.type);
        size_t fa = ft ? ft->align : 1;
        if (eff_pack && fa > eff_pack) fa = (size_t)eff_pack;
        offset = round_up(offset, fa);

        VatrFieldInfo *fi = &def->fields[field_idx];
        fi->name = el->u.struct_field.name;
        fi->type = ft;
        fi->offset = offset;
        fi->size = ft ? ft->size : 0;
        offset += fi->size;
        if (fa > max_eff_align) max_eff_align = fa;

        /* cache-line crossing warning (not specially handled = not preceded
         * by a cache_line_pad). */
        int preceded_by_pad = (i > 0 && body->items[i - 1]->kind ==
                                            VATR_NODE_CACHE_PAD);
        if (fi->size > 0 && (fi->offset % 64) + fi->size > 64 &&
            !preceded_by_pad) {
            cache_warning(tc, el,
                          "field '%.*s' at offset %zu spans a 64-byte cache "
                          "line boundary",
                          (int)fi->name.length, fi->name.start, fi->offset);
        }
        field_idx++;
    }

    size_t struct_align =
        layout->has_align ? (size_t)layout->align : max_eff_align;
    if (layout->has_align && layout->align < max_eff_align) {
        type_error(tc, struct_node,
                   "align (%llu) is smaller than the effective field "
                   "alignment (%zu); layout would misalign fields",
                   (unsigned long long)layout->align, max_eff_align);
    }

    def->align = struct_align;
    def->size = round_up(offset, struct_align);
}

/* ======================================================================= */
/* Enum layout computation                                                 */
/* ======================================================================= */

/*
 * Compute the tagged-union layout for an enum:
 *   tag (i32) @ 0, padding, then a payload union whose size/alignment is
 * derived from the largest variant's payload tuple (computed in order). The
 * union alignment is never smaller than the tag's (4 bytes).
 */
static void compute_enum_layout(TC *tc, const VatrNode *enum_node,
                                VatrEnumDef *def) {
    size_t max_payload_size = 0;
    size_t max_payload_align = 1;

    for (size_t i = 0; i < enum_node->u.enum_decl.variants.count; i++) {
        const VatrNode *vn = enum_node->u.enum_decl.variants.items[i];
        VatrEnumVariantInfo *vi = &def->variants[i];
        vi->name = vn->u.enum_variant.name;
        size_t n = vn->u.enum_variant.payloads.count;
        vi->payload_count = n;
        vi->payloads =
            (VatrType **)vatr_arena_calloc(tc->arena, n ? n : 1,
                                           sizeof(VatrType *));
        vi->payload_offsets =
            (size_t *)vatr_arena_calloc(tc->arena, n ? n : 1, sizeof(size_t));

        size_t off = 0;
        size_t al = 1;
        for (size_t j = 0; j < n; j++) {
            VatrType *pt =
                resolve_type(tc, vn->u.enum_variant.payloads.items[j]);
            vi->payloads[j] = pt;
            size_t pa = pt ? pt->align : 1;
            off = round_up(off, pa);
            vi->payload_offsets[j] = off;
            off += pt ? pt->size : 0;
            if (pa > al) al = pa;
        }
        vi->payload_size = off;
        vi->payload_align = al;
        if (vi->payload_size > max_payload_size) max_payload_size = vi->payload_size;
        if (vi->payload_align > max_payload_align) max_payload_align = vi->payload_align;
    }

    def->tag_size = 4; /* i32 tag */
    def->union_align = max_payload_align < 4 ? 4 : max_payload_align;
    def->union_offset = round_up(def->tag_size, def->union_align);
    def->union_size = max_payload_size;
    def->align = def->union_align;
    def->size = round_up(def->union_offset + def->union_size, def->align);
    def->self_type->size = def->size;
    def->self_type->align = def->align;
}

/* ======================================================================= */
/* Scopes and bindings                                                     */
/* ======================================================================= */

typedef struct Binding {
    VatrToken name;
    VatrType *type;
    int is_mut;
} Binding;

typedef struct Scope {
    struct Scope *parent;
    Binding *b;
    size_t n;
    size_t cap;
} Scope;

static Binding *lookup(TC *tc, Scope *scope, const VatrToken *name) {
    (void)tc;
    for (Scope *s = scope; s; s = s->parent) {
        for (size_t i = s->n; i > 0; i--) {
            if (tok_eq(&s->b[i - 1].name, name)) return &s->b[i - 1];
        }
    }
    return NULL;
}

static Binding *declare(TC *tc, Scope *scope, const VatrToken *name,
                        VatrType *type, int is_mut) {
    if (scope->n == scope->cap) {
        size_t nc = scope->cap ? scope->cap * 2 : 8;
        scope->b = (Binding *)grow(tc, scope->b, scope->n, nc, sizeof(Binding));
        scope->cap = nc;
    }
    Binding *b = &scope->b[scope->n++];
    b->name = *name;
    b->type = type;
    b->is_mut = is_mut;
    return b;
}

/* ======================================================================= */
/* Expression checking                                                     */
/* ======================================================================= */

static VatrType *check_expr(TC *tc, Scope *scope, const VatrNode *node);

static VatrType *prim_by_kind(TC *tc, VatrTypeKind k) {
    size_t sz = 1;
    switch (k) {
    case VATR_TYPE_I16: case VATR_TYPE_U16: sz = 2; break;
    case VATR_TYPE_I32: case VATR_TYPE_U32: case VATR_TYPE_F32: sz = 4; break;
    case VATR_TYPE_I64: case VATR_TYPE_U64: case VATR_TYPE_F64: sz = 8; break;
    default: sz = 1; break;
    }
    return mk_type(tc, k, sz, sz);
}

static int literal_fits(const VatrToken *tok, VatrTypeKind dest_kind) {
    uint64_t v = tok_to_u64(tok);
    switch (dest_kind) {
    case VATR_TYPE_I8: return v <= 127;
    case VATR_TYPE_I16: return v <= 32767;
    case VATR_TYPE_I32: return v <= 2147483647ULL;
    case VATR_TYPE_I64: return v <= 9223372036854775807ULL;
    case VATR_TYPE_U8: return v <= 255;
    case VATR_TYPE_U16: return v <= 65535;
    case VATR_TYPE_U32: return v <= 4294967295ULL;
    case VATR_TYPE_U64: return 1;
    default: return 0;
    }
}

/* Is `n` the integer literal 0? Used to allow `ptr == 0` null checks. */
static int is_null_literal(const VatrNode *n) {
    return n && n->kind == VATR_NODE_INT_LIT &&
           tok_to_u64(&n->u.int_lit.tok) == 0;
}

static VatrType *int_lit_type(TC *tc, const VatrNode *node) {
    const VatrToken *t = &node->u.int_lit.tok;
    /* detect an explicit integer suffix */
    int base = 10;
    size_t end = digit_run(t, &base);
    const char *suf = t->start + end;
    size_t sn = t->length - end;
    struct { const char *s; VatrTypeKind k; } suf_tab[] = {
        {"u8", VATR_TYPE_U8},   {"u16", VATR_TYPE_U16},
        {"u32", VATR_TYPE_U32}, {"u64", VATR_TYPE_U64},
        {"i8", VATR_TYPE_I8},   {"i16", VATR_TYPE_I16},
        {"i32", VATR_TYPE_I32}, {"i64", VATR_TYPE_I64},
    };
    for (size_t i = 0; i < sizeof(suf_tab) / sizeof(suf_tab[0]); i++) {
        if (sn == strlen(suf_tab[i].s) &&
            memcmp(suf, suf_tab[i].s, sn) == 0) {
            return prim_by_kind(tc, suf_tab[i].k);
        }
    }
    /* default: smallest int that holds the value */
    uint64_t v = tok_to_u64(t);
    if (v <= 2147483647ULL) return prim_by_kind(tc, VATR_TYPE_I32);
    if (v <= 4294967295ULL) return prim_by_kind(tc, VATR_TYPE_U32);
    if (v <= 9223372036854775807ULL) return prim_by_kind(tc, VATR_TYPE_I64);
    return prim_by_kind(tc, VATR_TYPE_U64);
}

/* Is src (typed by src_type) assignable to dest? Literals coerce into any
 * numeric of the same category when the value fits. */
static int compatible(TC *tc, const VatrType *dest, const VatrType *src,
                      const VatrNode *src_node) {
    (void)tc;
    if (types_equal(dest, src)) return 1;
    if (!dest || !src) return 0;
    /* Any object pointer converts to any other object pointer (C-like). This
     * lets `byte* p = malloc(100)` (void* -> byte*) and `free(p)` work. */
    if (dest->kind == VATR_TYPE_PTR && src->kind == VATR_TYPE_PTR) return 1;
    /* The integer literal 0 is a null pointer and can be assigned to any
     * pointer (and `p == 0` / `p != 0` are valid null checks). */
    if (dest->kind == VATR_TYPE_PTR && src_node &&
        src_node->kind == VATR_NODE_INT_LIT &&
        tok_to_u64(&src_node->u.int_lit.tok) == 0) {
        return 1;
    }
    if (src_node && src_node->kind == VATR_NODE_INT_LIT &&
        is_int_kind(dest->kind) && is_int_kind(src->kind)) {
        return literal_fits(&src_node->u.int_lit.tok, dest->kind);
    }
    /* an unsuffixed float literal coerces into any float type (f64->f32 etc.) */
    if (src_node && src_node->kind == VATR_NODE_FLOAT_LIT &&
        (dest->kind == VATR_TYPE_F32 || dest->kind == VATR_TYPE_F64) &&
        (src->kind == VATR_TYPE_F32 || src->kind == VATR_TYPE_F64)) {
        return 1;
    }
    /* --relax-types: allow implicit widening of non-literal values, but only
     * same-category and only to a strictly wider type. Narrowing (dest smaller
     * than src) is always rejected, in both modes, because it falls through. */
    if (tc->relax_types && !(src_node && is_literal(src_node))) {
        /* (literals are handled by the branches above; this guard keeps the
         * widening rule strictly about non-literal values) */
        if (is_int_kind(dest->kind) && is_int_kind(src->kind) &&
            dest->size > src->size) {
            return 1;
        }
        if (is_float_kind(dest->kind) && is_float_kind(src->kind) &&
            dest->size > src->size) {
            return 1;
        }
    }
    return 0;
}

static int is_assignable(const VatrNode *n) {
    if (!n) return 0;
    if (n->kind == VATR_NODE_IDENT || n->kind == VATR_NODE_FIELD ||
        n->kind == VATR_NODE_INDEX)
        return 1;
    /* `*p = v` -- dereference is assignable */
    if (n->kind == VATR_NODE_UNARY && n->u.unary.op == VATR_TOK_STAR)
        return 1;
    return 0;
}



static VatrType *type_of_primitive(TC *tc, VatrTypeKind k, size_t sz) {
    return mk_type(tc, k, sz, sz);
}

/* If one operand of a binary operation is an integer or float literal and the
 * other is a numeric type the literal value fits, promote the literal to the
 * other operand's type (mutating its resolved type so the backend sees
 * matching operand types). Returns the common type, or NULL if no promotion
 * applies. */
static VatrType *coerce_lit(TC *tc, const VatrNode *l, const VatrNode *r,
                            VatrType *lt, VatrType *rt) {
    (void)tc;
    if (!lt || !rt || types_equal(lt, rt)) return NULL;
    int l_lit, r_lit;
    if (is_int_kind(lt->kind) && is_int_kind(rt->kind)) {
        l_lit = l->kind == VATR_NODE_INT_LIT;
        r_lit = r->kind == VATR_NODE_INT_LIT;
    } else if (is_float_kind(lt->kind) && is_float_kind(rt->kind)) {
        l_lit = l->kind == VATR_NODE_FLOAT_LIT;
        r_lit = r->kind == VATR_NODE_FLOAT_LIT;
    } else {
        return NULL;
    }
    if (l_lit == r_lit) return NULL; /* both or neither literal: no promote */
    if (l_lit) {
        if (is_int_kind(rt->kind)
                ? literal_fits(&l->u.int_lit.tok, rt->kind)
                : 1 /* float literal -> any float type */) {
            ((VatrNode *)l)->resolved = rt;
            return rt;
        }
        return NULL;
    }
    if (is_int_kind(lt->kind) ? literal_fits(&r->u.int_lit.tok, lt->kind)
                              : 1) {
        ((VatrNode *)r)->resolved = lt;
        return lt;
    }
    return NULL;
}

static VatrType *check_binary(TC *tc, Scope *scope, const VatrNode *node) {
    const VatrTokenKind op = node->u.binary.op;
    const VatrNode *l = node->u.binary.lhs;
    const VatrNode *r = node->u.binary.rhs;

    if (op == VATR_TOK_ASSIGN) {
        if (!is_assignable(l)) {
            type_error(tc, node, "left side of '=' is not assignable");
            (void)check_expr(tc, scope, l);
            (void)check_expr(tc, scope, r);
            return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
        }
        /* a const binding is immutable */
        if (l->kind == VATR_NODE_IDENT) {
            Binding *b = lookup(tc, scope, &l->u.ident.name);
            if (b && !b->is_mut) {
                type_error(tc, node, "cannot assign to constant '%.*s'",
                           (int)b->name.length, b->name.start);
            }
        }
        VatrType *lt = check_expr(tc, scope, l);
        VatrType *rt = check_expr(tc, scope, r);
        if (lt && rt && !compatible(tc, lt, rt, r)) {
            type_error(tc, node, "cannot assign '%.*s' to '%.*s'",
                       (int)rt->kind, vatr_type_kind_name(rt->kind),
                       (int)lt->kind, vatr_type_kind_name(lt->kind));
        }
        return lt;
    }

    VatrType *lt = check_expr(tc, scope, l);
    VatrType *rt = check_expr(tc, scope, r);
    if (!lt || !rt) return type_of_primitive(tc, VATR_TYPE_INVALID, 0);

    /* promote an integer literal to match the other operand's integer type
     * (so `u64 + 1` is legal when 1 fits u64); result keeps the non-literal
     * operand's type. */
    {
        VatrType *common = coerce_lit(tc, l, r, lt, rt);
        if (common) {
            lt = common;
            rt = common;
        }
    }

    /* --relax-types: when both operands are numbers of differing width, the
     * operation is valid and its result takes the wider type. This covers a u8
     * pulled from an array used alongside i64/u64 values, and literals too
     * large for the narrow operand. The operand nodes keep their declared
     * (narrow) types -- the backend widens the narrower value at codegen time
     * -- so no manual wrapping is needed. Runs after coerce_lit: if a literal
     * already fit the narrow operand, the types are equal and this is a no-op. */
    if (tc->relax_types && !types_equal(lt, rt)) {
        if (is_int_kind(lt->kind) && is_int_kind(rt->kind) &&
            lt->size != rt->size) {
            VatrType *wider = lt->size > rt->size ? lt : rt;
            lt = wider;
            rt = wider;
        } else if (is_float_kind(lt->kind) && is_float_kind(rt->kind) &&
                   lt->size != rt->size) {
            VatrType *wider = lt->size > rt->size ? lt : rt;
            lt = wider;
            rt = wider;
        }
    }

    switch (op) {
    case VATR_TOK_PLUS:
    case VATR_TOK_MINUS:
    case VATR_TOK_STAR:
    case VATR_TOK_SLASH:
    case VATR_TOK_PERCENT:
        if (!is_numeric(lt->kind) || !is_numeric(rt->kind)) {
            type_error(tc, node, "arithmetic requires numeric operands, got "
                       "'%.*s' and '%.*s'",
                       (int)lt->kind, vatr_type_kind_name(lt->kind),
                       (int)rt->kind, vatr_type_kind_name(rt->kind));
            return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
        }
        if (!types_equal(lt, rt)) {
            type_error(tc, node, "operand types '%.*s' and '%.*s' do not match",
                       (int)lt->kind, vatr_type_kind_name(lt->kind),
                       (int)rt->kind, vatr_type_kind_name(rt->kind));
        }
        return lt;

    case VATR_TOK_EQEQ:
    case VATR_TOK_NEQ:
    case VATR_TOK_LT:
    case VATR_TOK_LE:
    case VATR_TOK_GT:
    case VATR_TOK_GE: {
        int lptr = lt->kind == VATR_TYPE_PTR;
        int rptr = rt->kind == VATR_TYPE_PTR;
        /* Two values of the same enum compare by tag (== and != only). */
        int enum_cmp = op == VATR_TOK_EQEQ || op == VATR_TOK_NEQ;
        if (enum_cmp && lt->kind == VATR_TYPE_ENUM &&
            rt->kind == VATR_TYPE_ENUM && lt->enum_def == rt->enum_def) {
            return type_of_primitive(tc, VATR_TYPE_BOOL, 1);
        }
        /* `ptr == 0` / `0 == ptr` is a valid null check; the codegen compares
         * the pointer against a null pointer of the same type. */
        int null_check = (lptr && is_null_literal(r)) ||
                         (rptr && is_null_literal(l));
        if (!is_numeric(lt->kind) && lt->kind != VATR_TYPE_BOOL && !lptr) {
            type_error(tc, node, "comparison requires comparable operands");
        }
        if (!is_numeric(rt->kind) && rt->kind != VATR_TYPE_BOOL && !rptr) {
            type_error(tc, node, "comparison requires comparable operands");
        }
        if (!null_check && !types_equal(lt, rt)) {
            type_error(tc, node, "comparison operand types do not match");
        }
        return type_of_primitive(tc, VATR_TYPE_BOOL, 1);
    }

    case VATR_TOK_ANDAND:
    case VATR_TOK_OROR:
        if (lt->kind != VATR_TYPE_BOOL || rt->kind != VATR_TYPE_BOOL) {
            type_error(tc, node, "logical operator requires bool operands");
        }
        return type_of_primitive(tc, VATR_TYPE_BOOL, 1);

    case VATR_TOK_AMP:
    case VATR_TOK_PIPE:
    case VATR_TOK_CARET:
        if (!is_int_kind(lt->kind) || !is_int_kind(rt->kind)) {
            type_error(tc, node, "bitwise operator requires integer operands");
        }
        if (!types_equal(lt, rt)) {
            type_error(tc, node, "bitwise operand types do not match");
        }
        return lt;

    case VATR_TOK_SHL:
    case VATR_TOK_SHR:
        if (!is_int_kind(lt->kind) || !is_int_kind(rt->kind)) {
            type_error(tc, node, "shift requires integer operands");
        }
        return lt;

    default:
        type_error(tc, node, "unsupported binary operator");
        return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    }
}

static VatrType *check_unary(TC *tc, Scope *scope, const VatrNode *node) {
    const VatrTokenKind op = node->u.unary.op;
    VatrType *t = check_expr(tc, scope, node->u.unary.operand);
    if (!t) return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    switch (op) {
    case VATR_TOK_BANG:
        if (t->kind != VATR_TYPE_BOOL) {
            type_error(tc, node, "'!' requires a bool operand");
        }
        return type_of_primitive(tc, VATR_TYPE_BOOL, 1);
    case VATR_TOK_MINUS:
    case VATR_TOK_PLUS:
        if (!is_numeric(t->kind)) {
            type_error(tc, node, "unary sign requires a numeric operand");
        }
        return t;
    case VATR_TOK_TILDE:
        if (!is_int_kind(t->kind)) {
            type_error(tc, node, "'~' requires an integer operand");
        }
        return t;
    case VATR_TOK_STAR:
        /* `*p`: operand must be a pointer; result is the pointee type. */
        if (t->kind != VATR_TYPE_PTR || !t->elem) {
            type_error(tc, node, "'*' requires a pointer operand");
            return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
        }
        return t->elem;
    case VATR_TOK_AMP:
        /* `&x`: operand must be assignable; result is a pointer to it. */
        if (!is_assignable(node->u.unary.operand)) {
            type_error(tc, node, "'&' requires an assignable operand");
            return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
        }
        {
            VatrType *pt = mk_type(tc, VATR_TYPE_PTR, sizeof(void *),
                                   sizeof(void *));
            pt->elem = t;
            return pt;
        }
    default:
        type_error(tc, node, "unsupported unary operator");
        return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    }
}

static VatrType *check_call(TC *tc, Scope *scope, const VatrNode *node) {
    const VatrNode *callee = node->u.call.callee;
    if (callee->kind != VATR_NODE_IDENT) {
        type_error(tc, node, "callee is not a plain function name");
        for (size_t i = 0; i < node->u.call.args.count; i++) {
            (void)check_expr(tc, scope, node->u.call.args.items[i]);
        }
        return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    }
    /* layout intrinsics (emitted by the backend for the C driver's
     * sizeof/offsetof verification): zero-argument, return i64. */
    {
        const VatrToken *nm = &callee->u.ident.name;
        const char *s = nm->start;
        size_t len = nm->length;
        int is_intrin = 0;
        if (len > 11 && strncmp(s, "__vatr_", 7) == 0) {
            if (strncmp(s + 7, "sizeof_", 7) == 0 ||
                strncmp(s + 7, "llvm_", 5) == 0 ||
                strncmp(s + 7, "offsetof_", 9) == 0 ||
                strncmp(s + 7, "llvm_offsetof_", 14) == 0)
                is_intrin = 1;
        }
        if (is_intrin) {
            if (node->u.call.args.count != 0) {
                type_error(tc, node, "layout intrinsic '%.*s' takes no arguments",
                           (int)len, s);
            }
            for (size_t i = 0; i < node->u.call.args.count; i++) {
                (void)check_expr(tc, scope, node->u.call.args.items[i]);
            }
            return type_of_primitive(tc, VATR_TYPE_I64, 8);
        }
    }
    VatrFuncSig *sig = find_func(tc, &callee->u.ident.name);
    if (!sig) {
        type_error(tc, node, "call to unknown function '%.*s'",
                   (int)callee->u.ident.name.length, callee->u.ident.name.start);
        for (size_t i = 0; i < node->u.call.args.count; i++) {
            (void)check_expr(tc, scope, node->u.call.args.items[i]);
        }
        return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    }
    if (node->u.call.args.count != sig->param_count) {
        type_error(tc, node, "function '%.*s' expects %zu argument(s), got %zu",
                   (int)sig->name.length, sig->name.start, sig->param_count,
                   node->u.call.args.count);
    }
    size_t n = node->u.call.args.count < sig->param_count
                   ? node->u.call.args.count
                   : sig->param_count;
    for (size_t i = 0; i < node->u.call.args.count; i++) {
        VatrType *at = check_expr(tc, scope, node->u.call.args.items[i]);
        if (i < n && at && !compatible(tc, sig->params[i], at,
                                       node->u.call.args.items[i])) {
            type_error(tc, node, "argument %zu of '%.*s' has type '%.*s', "
                       "expected '%.*s'",
                       i + 1, (int)sig->name.length, sig->name.start,
                       (int)at->kind, vatr_type_kind_name(at->kind),
                       (int)sig->params[i]->kind,
                       vatr_type_kind_name(sig->params[i]->kind));
        }
    }
    return sig->ret_type;
}

static VatrType *check_field(TC *tc, Scope *scope, const VatrNode *node) {
    VatrType *base = check_expr(tc, scope, node->u.field.base);
    if (!base) return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    VatrStructDef *def = NULL;
    if (node->u.field.via_arrow) {
        if (base->kind == VATR_TYPE_PTR && base->elem &&
            base->elem->kind == VATR_TYPE_STRUCT) {
            def = base->elem->struct_def;
        } else {
            type_error(tc, node, "cannot dereference a non-struct pointer");
        }
    } else {
        if (base->kind == VATR_TYPE_STRUCT) {
            def = base->struct_def;
        } else {
            type_error(tc, node, "cannot access field of non-struct type '%.*s'",
                       (int)base->kind, vatr_type_kind_name(base->kind));
        }
    }
    if (!def) return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    for (size_t i = 0; i < def->field_count; i++) {
        if (tok_eq(&def->fields[i].name, &node->u.field.field)) {
            return def->fields[i].type;
        }
    }
    type_error(tc, node, "struct '%.*s' has no field '%.*s'",
               (int)def->name.length, def->name.start,
               (int)node->u.field.field.length, node->u.field.field.start);
    return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
}

static VatrType *check_index(TC *tc, Scope *scope, const VatrNode *node) {
    VatrType *base = check_expr(tc, scope, node->u.index.base);
    VatrType *idx = check_expr(tc, scope, node->u.index.index);
    if (idx && !is_int_kind(idx->kind)) {
        type_error(tc, node, "index must be an integer");
    }
    if (!base) return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    if (base->kind == VATR_TYPE_ARRAY) return base->elem;
    if (base->kind == VATR_TYPE_PTR) return base->elem;
    type_error(tc, node, "cannot index a value of type '%.*s'",
               (int)base->kind, vatr_type_kind_name(base->kind));
    return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
}

static VatrType *check_enum_ctor(TC *tc, Scope *scope, const VatrNode *node) {
    const VatrToken *en = &node->u.enum_ctor.enum_name;
    const VatrToken *vn = &node->u.enum_ctor.variant_name;
    VatrEnumDef *edef = find_enum(tc, en);
    if (!edef) {
        type_error(tc, node, "unknown enum '%.*s'", (int)en->length, en->start);
        return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    }
    size_t tag = enum_variant_tag(edef, vn);
    if (tag == (size_t)-1) {
        type_error(tc, node, "enum '%.*s' has no variant '%.*s'",
                   (int)en->length, en->start, (int)vn->length, vn->start);
        return edef->self_type;
    }
    const VatrEnumVariantInfo *vi = &edef->variants[tag];
    if (node->u.enum_ctor.args.count != vi->payload_count) {
        type_error(tc, node,
                   "variant '%.*s::%.*s' expects %zu payload(s), got %zu",
                   (int)en->length, en->start, (int)vn->length, vn->start,
                   vi->payload_count, node->u.enum_ctor.args.count);
        return edef->self_type;
    }
    for (size_t i = 0; i < node->u.enum_ctor.args.count; i++) {
        VatrType *at =
            check_expr(tc, scope, node->u.enum_ctor.args.items[i]);
        VatrType *pt = vi->payloads[i];
        if (at && pt &&
            !compatible(tc, pt, at, node->u.enum_ctor.args.items[i])) {
            type_error(tc, node,
                       "payload %zu of '%.*s::%.*s' expects '%.*s', got '%.*s'",
                       i, (int)en->length, en->start, (int)vn->length, vn->start,
                       (int)pt->kind, vatr_type_kind_name(pt->kind),
                       (int)at->kind, vatr_type_kind_name(at->kind));
        }
    }
    return edef->self_type;
}

/* Resolve a parser-produced `a::b[::c...][(args)]` reference. The parser cannot
 * tell enum constructors (`TokenKind::INT(5)`), module calls
 * (`mem::arena_alloc(x)`) and module-qualified constructors
 * (`types::Color::Red`) apart, so this pass decides and rewrites the node into
 * either an enum constructor (VATR_NODE_ENUM_CTOR) or a plain call to a
 * mangled identifier (VATR_NODE_CALL) that the backends already handle. */
static VatrType *check_scoped_ref(TC *tc, Scope *scope, const VatrNode *node) {
    VatrNode *n = (VatrNode *)node;
    const VatrNodeList *pre = &n->u.scoped_ref.prefix;
    const VatrToken name_tok = n->u.scoped_ref.name;
    const VatrNodeList args_tok = n->u.scoped_ref.args;
    const int has_args = n->u.scoped_ref.has_args;
    VatrToken p0_tok = {0};
    VatrToken p1_tok = {0};
    if (pre->count >= 1) p0_tok = pre->items[0]->u.ident.name;
    if (pre->count >= 2) p1_tok = pre->items[1]->u.ident.name;

    /* Plain enum constructor: `EnumName::Variant[(args)]` where the single
     * prefix is a locally-known enum type. */
    if (pre->count == 1) {
        if (find_enum(tc, &p0_tok)) {
            n->kind = VATR_NODE_ENUM_CTOR;
            n->u.enum_ctor.enum_name = p0_tok;
            n->u.enum_ctor.variant_name = name_tok;
            n->u.enum_ctor.args = args_tok;
            return check_enum_ctor(tc, scope, n);
        }
        const VatrModuleEntry *m = find_module(tc, &p0_tok);
        if (m) {
            if (has_args) {
                /* module function call: `module::fn(args)` */
                if (!module_exports_func(m, &name_tok)) {
                    type_error(tc, node,
                               "module '%.*s' has no function '%.*s'",
                               (int)p0_tok.length, p0_tok.start,
                               (int)name_tok.length, name_tok.start);
                    for (size_t i = 0; i < args_tok.count; i++)
                        (void)check_expr(tc, scope, args_tok.items[i]);
                    return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
                }
                VatrToken mangled = mangle_tok(tc, m, &name_tok);
                VatrNode *callee = vatr_node_new(tc->arena, VATR_NODE_IDENT,
                                                 node->line, node->col);
                callee->u.ident.name = mangled;
                n->kind = VATR_NODE_CALL;
                n->u.call.callee = callee;
                n->u.call.args = args_tok;
                return check_call(tc, scope, n);
            }
            /* no args: a bare module type reference is not a value here */
            type_error(tc, node,
                       "'%.*s::%.*s' is a type, not a value",
                       (int)p0_tok.length, p0_tok.start,
                       (int)name_tok.length, name_tok.start);
            return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
        }
        type_error(tc, node, "unknown scoped name '%.*s'",
                   (int)p0_tok.length, p0_tok.start);
        return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    }

    /* Module-qualified enum constructor: `module::EnumName::Variant[(args)]`. */
    if (pre->count == 2) {
        const VatrModuleEntry *m = find_module(tc, &p0_tok);
        if (!m || !module_exports_enum(m, &p1_tok)) {
            type_error(tc, node,
                       "module '%.*s' has no enum '%.*s'",
                       (int)p0_tok.length, p0_tok.start,
                       (int)p1_tok.length, p1_tok.start);
            return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
        }
        VatrToken mangled = mangle_tok(tc, m, &p1_tok);
        n->kind = VATR_NODE_ENUM_CTOR;
        n->u.enum_ctor.enum_name = mangled;
        n->u.enum_ctor.variant_name = name_tok;
        n->u.enum_ctor.args = args_tok;
        return check_enum_ctor(tc, scope, n);
    }

    type_error(tc, node, "invalid scoped reference (too many '::')");
    return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
}

static VatrType *check_expr_inner(TC *tc, Scope *scope, const VatrNode *node) {
    if (!node) return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    switch (node->kind) {
    case VATR_NODE_INT_LIT: return int_lit_type(tc, node);
    case VATR_NODE_CHAR_LIT: return type_of_primitive(tc, VATR_TYPE_U8, 1);
    case VATR_NODE_FLOAT_LIT: {
        const VatrToken *t = &node->u.float_lit.tok;
        size_t n = t->length;
        if (n >= 3 && memcmp(t->start + n - 3, "f32", 3) == 0)
            return type_of_primitive(tc, VATR_TYPE_F32, 4);
        return type_of_primitive(tc, VATR_TYPE_F64, 8);
    }
    case VATR_NODE_BOOL_LIT:
        return type_of_primitive(tc, VATR_TYPE_BOOL, 1);
    case VATR_NODE_STRING_LIT: {
        VatrType *pt = mk_type(tc, VATR_TYPE_PTR, sizeof(void *), sizeof(void *));
        pt->elem = type_of_primitive(tc, VATR_TYPE_U8, 1);
        return pt;
    }
    case VATR_NODE_IDENT: {
        Binding *b = lookup(tc, scope, &node->u.ident.name);
        if (!b) {
            type_error(tc, node, "undefined identifier '%.*s'",
                       (int)node->u.ident.name.length, node->u.ident.name.start);
            return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
        }
        return b->type;
    }
    case VATR_NODE_BINARY: return check_binary(tc, scope, node);
    case VATR_NODE_UNARY: return check_unary(tc, scope, node);
    case VATR_NODE_CALL: return check_call(tc, scope, node);
    case VATR_NODE_FIELD: return check_field(tc, scope, node);
    case VATR_NODE_INDEX: return check_index(tc, scope, node);
    case VATR_NODE_ENUM_CTOR: return check_enum_ctor(tc, scope, node);
    case VATR_NODE_SCOPED_REF: return check_scoped_ref(tc, scope, node);
    case VATR_NODE_SPAWN: {
        /* `spawn call` starts a thread running `call`; the value is an opaque
         * handle (i64) used by `sync` to join the thread. The spawned call may
         * return void (fire-and-forget) or a value (discarded). */
        (void)check_call(tc, scope, node->u.spawn.call);
        return type_of_primitive(tc, VATR_TYPE_I64, 8);
    }
    case VATR_NODE_SYNC: {
        VatrType *ht = check_expr(tc, scope, node->u.sync.handle);
        if (ht && !is_int_kind(ht->kind)) {
            type_error(tc, node, "sync requires a spawn handle (integer)");
        }
        return type_of_primitive(tc, VATR_TYPE_VOID, 0);
    }
    default:
        type_error(tc, node, "unsupported expression '%s'",
                   vatr_node_kind_name(node->kind));
        return type_of_primitive(tc, VATR_TYPE_INVALID, 0);
    }
}

/* Annotate every expression node with its resolved type so later passes
 * (e.g. the LLVM backend) can read the type directly off the AST. */
static VatrType *check_expr(TC *tc, Scope *scope, const VatrNode *node) {
    VatrType *t = check_expr_inner(tc, scope, node);
    if (node) ((VatrNode *)node)->resolved = t;
    return t;
}

/* ======================================================================= */
/* Statement checking                                                      */
/* ======================================================================= */

static void check_stmt(TC *tc, Scope *scope, VatrType *ret_type,
                       const VatrNode *node);
static void check_block(TC *tc, Scope *parent, VatrType *ret_type,
                        const VatrNode *block);

static void check_match(TC *tc, Scope *scope, VatrType *ret_type,
                        const VatrNode *node) {
    VatrType *st = check_expr(tc, scope, node->u.match.subject);
    if (!st) return;
    if (st->kind != VATR_TYPE_ENUM) {
        type_error(tc, node, "match subject must be an enum, got '%.*s'",
                   (int)st->kind, vatr_type_kind_name(st->kind));
        return;
    }
    VatrEnumDef *edef = st->enum_def;
    for (size_t i = 0; i < node->u.match.arms.count; i++) {
        const VatrNode *arm = node->u.match.arms.items[i];
        Scope child;
        memset(&child, 0, sizeof(child));
        child.parent = scope;
        if (!arm->u.match_arm.is_wildcard) {
            const VatrToken *en = &arm->u.match_arm.enum_name;
            const VatrToken *vn = &arm->u.match_arm.variant_name;
            /* A module-qualified arm `module::Enum::Variant` names the enum
             * through an import; resolve it to the mangled enum name. */
            VatrToken en_mangled;
            if (arm->u.match_arm.module.length > 0) {
                const VatrModuleEntry *m =
                    find_module(tc, &arm->u.match_arm.module);
                if (!m) {
                    type_error(tc, arm, "unknown module '%.*s'",
                               (int)arm->u.match_arm.module.length,
                               arm->u.match_arm.module.start);
                    en_mangled = *en;
                } else if (!module_exports_enum(m, en)) {
                    type_error(tc, arm, "module '%.*s' has no enum '%.*s'",
                               (int)arm->u.match_arm.module.length,
                               arm->u.match_arm.module.start,
                               (int)en->length, en->start);
                    en_mangled = *en;
                } else {
                    en_mangled = mangle_tok(tc, m, en);
                }
                en = &en_mangled;
            }
            if (!tok_eq(en, &edef->name)) {
                type_error(tc, arm,
                           "arm pattern '%.*s::%.*s' does not match subject "
                           "enum '%.*s'",
                           (int)en->length, en->start, (int)vn->length, vn->start,
                           (int)edef->name.length, edef->name.start);
            }
            size_t tag = enum_variant_tag(edef, vn);
            if (tag == (size_t)-1) {
                type_error(tc, arm, "enum '%.*s' has no variant '%.*s'",
                           (int)edef->name.length, edef->name.start,
                           (int)vn->length, vn->start);
            } else {
                const VatrEnumVariantInfo *vi = &edef->variants[tag];
                if (arm->u.match_arm.bindings.count != vi->payload_count) {
                    type_error(tc, arm,
                               "arm '%.*s::%.*s' must bind %zu payload(s), "
                               "got %zu",
                               (int)en->length, en->start, (int)vn->length,
                               vn->start, vi->payload_count,
                               arm->u.match_arm.bindings.count);
                } else {
                    for (size_t j = 0; j < vi->payload_count; j++) {
                        const VatrNode *b = arm->u.match_arm.bindings.items[j];
                        declare(tc, &child, &b->u.ident.name, vi->payloads[j], 0);
                    }
                }
            }
        }
        if (arm->u.match_arm.body) {
            if (arm->u.match_arm.body->kind == VATR_NODE_BLOCK)
                check_block(tc, &child, ret_type, arm->u.match_arm.body);
            else
                check_stmt(tc, &child, ret_type, arm->u.match_arm.body);
        }
    }
}

static void check_block(TC *tc, Scope *parent, VatrType *ret_type,
                        const VatrNode *block) {
    Scope child;
    memset(&child, 0, sizeof(child));
    child.parent = parent;
    for (size_t i = 0; i < block->u.block.stmts.count; i++) {
        check_stmt(tc, &child, ret_type, block->u.block.stmts.items[i]);
    }
}

static void check_stmt(TC *tc, Scope *scope, VatrType *ret_type,
                       const VatrNode *node) {
    switch (node->kind) {
    case VATR_NODE_LET: {
        VatrType *init_t = NULL;
        if (node->u.let.init) init_t = check_expr(tc, scope, node->u.let.init);
        VatrType *anno_t =
            node->u.let.type ? resolve_type(tc, node->u.let.type) : NULL;
        VatrType *type = NULL;
        if (anno_t) {
            type = anno_t;
            if (init_t && !compatible(tc, anno_t, init_t, node->u.let.init)) {
                type_error(tc, node, "cannot initialise '%.*s' of type '%.*s' "
                           "with '%.*s'",
                           (int)node->u.let.name.length, node->u.let.name.start,
                           (int)anno_t->kind, vatr_type_kind_name(anno_t->kind),
                           (int)init_t->kind, vatr_type_kind_name(init_t->kind));
            }
        } else if (init_t) {
            type = init_t;
        } else {
            type_error(tc, node, "cannot infer type of '%.*s' without an "
                       "initialiser",
                       (int)node->u.let.name.length, node->u.let.name.start);
            type = type_of_primitive(tc, VATR_TYPE_INVALID, 0);
        }
        /* `const` bindings are immutable; plain declarations are mutable. */
        declare(tc, scope, &node->u.let.name, type, !node->u.let.is_const);
        ((VatrNode *)node)->resolved = type;
        break;
    }
    case VATR_NODE_IF: {
        VatrType *ct = check_expr(tc, scope, node->u.if_stmt.cond);
        if (ct && ct->kind != VATR_TYPE_BOOL) {
            type_error(tc, node, "if condition must be bool, got '%.*s'",
                       (int)ct->kind, vatr_type_kind_name(ct->kind));
        }
        check_block(tc, scope, ret_type, node->u.if_stmt.then_body);
        if (node->u.if_stmt.else_body) {
            /* else body may be a block (`else { ... }`) or a nested if
             * (`else if ...`); check each accordingly. */
            if (node->u.if_stmt.else_body->kind == VATR_NODE_BLOCK)
                check_block(tc, scope, ret_type, node->u.if_stmt.else_body);
            else
                check_stmt(tc, scope, ret_type, node->u.if_stmt.else_body);
        }
        break;
    }
    case VATR_NODE_WHILE: {
        VatrType *ct = check_expr(tc, scope, node->u.while_stmt.cond);
        if (ct && ct->kind != VATR_TYPE_BOOL) {
            type_error(tc, node, "while condition must be bool, got '%.*s'",
                       (int)ct->kind, vatr_type_kind_name(ct->kind));
        }
        tc->loop_depth++;
        check_block(tc, scope, ret_type, node->u.while_stmt.body);
        tc->loop_depth--;
        break;
    }
    case VATR_NODE_FOR: {
        if (node->u.for_stmt.init) {
            if (node->u.for_stmt.init->kind == VATR_NODE_LET)
                check_stmt(tc, scope, ret_type, node->u.for_stmt.init);
            else
                (void)check_expr(tc, scope, node->u.for_stmt.init);
        }
        if (node->u.for_stmt.cond) {
            VatrType *ct = check_expr(tc, scope, node->u.for_stmt.cond);
            if (ct && ct->kind != VATR_TYPE_BOOL) {
                type_error(tc, node, "for condition must be bool");
            }
        }
        if (node->u.for_stmt.step)
            (void)check_expr(tc, scope, node->u.for_stmt.step);
        tc->loop_depth++;
        check_block(tc, scope, ret_type, node->u.for_stmt.body);
        tc->loop_depth--;
        break;
    }
    case VATR_NODE_BREAK:
    case VATR_NODE_CONTINUE:
        if (tc->loop_depth == 0) {
            type_error(tc, node, "'%s' used outside of a loop",
                       node->kind == VATR_NODE_BREAK ? "break" : "continue");
        }
        break;
    case VATR_NODE_RETURN: {
         if (node->u.ret.value) {
             VatrType *vt = check_expr(tc, scope, node->u.ret.value);
             /* promote a literal (int or float) to the function return type
              * when it fits, so `f() -> u64 { return 1; }` is legal. */
             if (vt && ret_type &&
                 node->u.ret.value->kind == VATR_NODE_INT_LIT &&
                 is_int_kind(vt->kind) && is_int_kind(ret_type->kind) &&
                 literal_fits(&node->u.ret.value->u.int_lit.tok,
                              ret_type->kind)) {
                 node->u.ret.value->resolved = ret_type;
                 vt = ret_type;
             } else if (vt && ret_type &&
                        node->u.ret.value->kind == VATR_NODE_FLOAT_LIT &&
                        is_float_kind(vt->kind) && is_float_kind(ret_type->kind)) {
                 node->u.ret.value->resolved = ret_type;
                 vt = ret_type;
             }
             if (ret_type && ret_type->kind == VATR_TYPE_VOID) {
                 type_error(tc, node,
                            "cannot return a value from a void function");
             } else if (vt && ret_type &&
                        !compatible(tc, ret_type, vt, node->u.ret.value)) {
                type_error(tc, node, "return type '%.*s' does not match "
                           "function return type '%.*s'",
                           (int)vt->kind, vatr_type_kind_name(vt->kind),
                           (int)ret_type->kind,
                           vatr_type_kind_name(ret_type->kind));
            }
        } else if (ret_type && ret_type->kind != VATR_TYPE_VOID) {
            type_error(tc, node,
                       "function must return a value of type '%.*s'",
                       (int)ret_type->kind, vatr_type_kind_name(ret_type->kind));
        }
        break;
    }
    case VATR_NODE_PARALLEL_FOR: {
        VatrType *st = check_expr(tc, scope, node->u.parallel_for.start);
        VatrType *et = check_expr(tc, scope, node->u.parallel_for.end);
        if ((st && !is_int_kind(st->kind)) || (et && !is_int_kind(et->kind))) {
            type_error(tc, node, "parallel_for range bounds must be integers");
        }
        /* promote a literal bound to the other bound's type so the loop
         * variable takes the widest of the two (e.g. `0..n` with n: i64). */
        if (st && et) {
            VatrType *common = coerce_lit(tc, node->u.parallel_for.start,
                                          node->u.parallel_for.end, st, et);
            if (common) {
                st = common;
                et = common;
            }
        }
        /* a literal-bound range defaults the loop variable to i64 so the body
         * can accumulate into i64 scalars without explicit annotations */
        VatrType *vtype = st ? st : type_of_primitive(tc, VATR_TYPE_U64, 8);
        if (node->u.parallel_for.start->kind == VATR_NODE_INT_LIT ||
            node->u.parallel_for.end->kind == VATR_NODE_INT_LIT)
            vtype = type_of_primitive(tc, VATR_TYPE_I64, 8);
        Scope child;
        memset(&child, 0, sizeof(child));
        child.parent = scope;
        declare(tc, &child, &node->u.parallel_for.var, vtype, 0);
        for (size_t i = 0; i < node->u.parallel_for.body->u.block.stmts.count;
             i++) {
            check_stmt(tc, &child, ret_type,
                       node->u.parallel_for.body->u.block.stmts.items[i]);
        }
        break;
    }
    case VATR_NODE_BLOCK:
        check_block(tc, scope, ret_type, node);
        break;
    case VATR_NODE_MATCH:
        check_match(tc, scope, ret_type, node);
        break;
    case VATR_NODE_EXPR_STMT:
        (void)check_expr(tc, scope, node->u.expr_stmt.expr);
        break;
    default:
        break;
    }
}

static void check_func_body(TC *tc, const VatrNode *fn, VatrFuncSig *sig) {
    Scope top;
    memset(&top, 0, sizeof(top));
    /* parameters are visible in the body */
    for (size_t i = 0; i < fn->u.func.params.count; i++) {
        const VatrNode *prm = fn->u.func.params.items[i];
        declare(tc, &top, &prm->u.param.name, sig->params[i], 1);
    }
    for (size_t i = 0; i < fn->u.func.body->u.block.stmts.count; i++) {
        check_stmt(tc, &top, sig->ret_type,
                   fn->u.func.body->u.block.stmts.items[i]);
    }
}

static void check_kernel_body(TC *tc, const VatrNode *kn, VatrFuncSig *sig) {
    Scope top;
    memset(&top, 0, sizeof(top));
    for (size_t i = 0; i < kn->u.kernel.params.count; i++) {
        const VatrNode *prm = kn->u.kernel.params.items[i];
        declare(tc, &top, &prm->u.param.name, sig->params[i], 1);
    }
    for (size_t i = 0; i < kn->u.kernel.body->u.block.stmts.count; i++) {
        check_stmt(tc, &top, sig->ret_type,
                   kn->u.kernel.body->u.block.stmts.items[i]);
    }
}

/* Register a compiler builtin function (no source body). If a function with the
 * same name was already declared (e.g. an `extern` prototype), the user
 * declaration wins and the builtin is not registered. */
static void register_builtin(TC *tc, VatrArena *arena, const char *name,
                             VatrType **params, size_t nparams,
                             VatrType *ret) {
    size_t nlen = strlen(name);
    for (size_t i = 0; i < tc->func_count; i++) {
        if (tc->funcs[i].name.length == nlen &&
            memcmp(tc->funcs[i].name.start, name, nlen) == 0)
            return;
    }
    if (tc->func_count == tc->func_cap) {
        size_t nc = tc->func_cap ? tc->func_cap * 2 : 8;
        tc->funcs = (VatrFuncSig *)grow(tc, tc->funcs, tc->func_count, nc,
                                        sizeof(VatrFuncSig));
        tc->func_cap = nc;
    }
    VatrFuncSig *sig = &tc->funcs[tc->func_count++];
    memset(sig, 0, sizeof(*sig));
    sig->name.start = name;
    sig->name.length = nlen;
    sig->param_count = (uint32_t)nparams;
    sig->params = (VatrType **)vatr_arena_calloc(arena, 1, sizeof(VatrType *));
    for (size_t i = 0; i < nparams; i++) sig->params[i] = params[i];
    sig->ret_type = ret;
    sig->is_builtin = 1;
}

/* ======================================================================= */
/* Entry point                                                             */
/* ======================================================================= */

VatrTypeResult vatr_typecheck(const VatrNode *program, VatrArena *arena,
                              const VatrTypeOptions *opts) {
    TC tc;
    memset(&tc, 0, sizeof(tc));
    tc.arena = arena;
    tc.relax_types = opts && opts->relax_types;
    tc.modules = opts ? opts->modules : NULL;

    const VatrNodeList *items = &program->u.program.items;

    /* pass 1: register struct names (self types reserved) */
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *n = items->items[i];
        if (n->kind != VATR_NODE_STRUCT) continue;
        if (find_struct(&tc, &n->u.strukt.name)) {
            type_error(&tc, n, "duplicate struct '%.*s'",
                       (int)n->u.strukt.name.length, n->u.strukt.name.start);
            continue;
        }
        if (tc.struct_count == tc.struct_cap) {
            size_t nc = tc.struct_cap ? tc.struct_cap * 2 : 8;
            tc.structs = (VatrStructDef **)grow(&tc, tc.structs,
                                                tc.struct_count, nc,
                                                sizeof(VatrStructDef *));
            tc.struct_cap = nc;
        }
        VatrStructDef *def = (VatrStructDef *)vatr_arena_calloc(
            arena, 1, sizeof(VatrStructDef));
        def->name = n->u.strukt.name;
        def->has_align = n->u.strukt.layout.has_align;
        def->align_decl = n->u.strukt.layout.align;
        def->has_pack = n->u.strukt.layout.has_pack;
        def->pack_decl = n->u.strukt.layout.pack;
        def->self_type = mk_type(&tc, VATR_TYPE_STRUCT, 0, 1);
        def->self_type->struct_def = def;
        tc.structs[tc.struct_count++] = def;
    }

    /* pass 1b: register enum names AND compute their layouts, BEFORE struct
     * layout (pass 2). A struct field may reference an enum type, so the enum
     * must have its final size by the time compute_layout runs.
     *
     * This is two sub-passes: first reserve every enum name + self_type (so a
     * self-referential payload like `Binary(Expr*, BinOp, Expr*)` can resolve
     * `Expr` to its own self_type), then compute layouts now that all names
     * exist. Variant payloads that are pointers or primitives need no struct
     * sizes; a struct used as an enum payload by value would still resolve
     * (its self_type is reserved in pass 1) though its size may not be final. */
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *n = items->items[i];
        if (n->kind != VATR_NODE_ENUM_DECL) continue;
        if (find_enum(&tc, &n->u.enum_decl.name)) {
            type_error(&tc, n, "duplicate enum '%.*s'",
                       (int)n->u.enum_decl.name.length,
                       n->u.enum_decl.name.start);
            continue;
        }
        if (tc.enum_count == tc.enum_cap) {
            size_t nc = tc.enum_cap ? tc.enum_cap * 2 : 8;
            tc.enums = (VatrEnumDef **)grow(&tc, tc.enums, tc.enum_count, nc,
                                            sizeof(VatrEnumDef *));
            tc.enum_cap = nc;
        }
        VatrEnumDef *def = (VatrEnumDef *)vatr_arena_calloc(
            arena, 1, sizeof(VatrEnumDef));
        def->name = n->u.enum_decl.name;
        def->self_type = mk_type(&tc, VATR_TYPE_ENUM, 0, 1);
        def->self_type->enum_def = def;
        tc.enums[tc.enum_count++] = def;
    }
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *n = items->items[i];
        if (n->kind != VATR_NODE_ENUM_DECL) continue;
        VatrEnumDef *def = find_enum(&tc, &n->u.enum_decl.name);
        if (!def) continue;
        def->variant_count = n->u.enum_decl.variants.count;
        def->variants = (VatrEnumVariantInfo *)vatr_arena_calloc(
            tc.arena, def->variant_count ? def->variant_count : 1,
            sizeof(VatrEnumVariantInfo));
        compute_enum_layout(&tc, n, def);
        def->self_type->size = def->size;
        def->self_type->align = def->align;
    }

    /* pass 2: resolve field types and compute layouts */
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *n = items->items[i];
        if (n->kind != VATR_NODE_STRUCT) continue;
        VatrStructDef *def = find_struct(&tc, &n->u.strukt.name);
        if (!def) continue;
        if (n->u.strukt.has_layout &&
            !validate_layout(&tc, n, &n->u.strukt.layout)) {
            continue; /* invalid annotation: leave layout uncomputed */
        }
        /* count real fields (cache_line_pad is padding, not a field) */
        size_t nfields = 0;
        for (size_t f = 0; f < n->u.strukt.fields.count; f++) {
            if (n->u.strukt.fields.items[f]->kind == VATR_NODE_STRUCT_FIELD)
                nfields++;
        }
        def->field_count = nfields;
        def->fields = (VatrFieldInfo *)vatr_arena_calloc(
            arena, nfields ? nfields : 1, sizeof(VatrFieldInfo));
        compute_layout(&tc, n, def);
        def->self_type->size = def->size;
        def->self_type->align = def->align;
    }

    /* pass 3: function/kernel signatures */
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *n = items->items[i];
        if (n->kind != VATR_NODE_FUNC && n->kind != VATR_NODE_KERNEL) continue;
        /* Reject duplicate function/kernel names. Later, call resolution
         * (find_func) and codegen resolve by NAME, always returning the FIRST
         * same-name signature. If two same-name functions were both
         * registered, a later one with fewer params would have its (shorter)
         * param node list indexed against the first signature's param_count,
         * reading past the end. Reject up front so codegen never runs. */
        const VatrToken *dname = (n->kind == VATR_NODE_KERNEL)
                                     ? &n->u.kernel.name : &n->u.func.name;
        if (find_func(&tc, dname) != NULL) {
            type_error(&tc, n, "duplicate function definition '%.*s'",
                       (int)dname->length, dname->start);
            continue;
        }
        if (tc.func_count == tc.func_cap) {
            size_t nc = tc.func_cap ? tc.func_cap * 2 : 8;
            tc.funcs = (VatrFuncSig *)grow(&tc, tc.funcs, tc.func_count, nc,
                                           sizeof(VatrFuncSig));
            tc.func_cap = nc;
        }
        VatrFuncSig *sig = &tc.funcs[tc.func_count++];
        memset(sig, 0, sizeof(*sig));
        sig->is_kernel = n->kind == VATR_NODE_KERNEL;
        if (sig->is_kernel) {            sig->name = n->u.kernel.name;
            sig->param_count = n->u.kernel.params.count;
            sig->params = (VatrType **)vatr_arena_calloc(
                arena, sig->param_count ? sig->param_count : 1,
                sizeof(VatrType *));
            for (size_t j = 0; j < sig->param_count; j++) {
                sig->params[j] = resolve_type(&tc, n->u.kernel.params.items[j]
                                                       ->u.param.type);
            }
            sig->ret_type = type_of_primitive(&tc, VATR_TYPE_VOID, 0);
        } else {
            sig->name = n->u.func.name;
            sig->is_extern = n->u.func.is_extern;
            sig->param_count = n->u.func.params.count;
            sig->params = (VatrType **)vatr_arena_calloc(
                arena, sig->param_count ? sig->param_count : 1,
                sizeof(VatrType *));
            for (size_t j = 0; j < sig->param_count; j++) {
                sig->params[j] = resolve_type(&tc, n->u.func.params.items[j]
                                                       ->u.param.type);
            }
            sig->ret_type = n->u.func.ret_type
                                ? resolve_type(&tc, n->u.func.ret_type)
                                : type_of_primitive(&tc, VATR_TYPE_VOID, 0);
        }
    }

    /* Register the compiler-provided builtins that back the FFI: `puts`,
     * `malloc` and `free` come from the C runtime, and `__vatr_print` is a
     * Vatric helper that prints a NUL-terminated string plus a newline. The
     * AOT backend lowers them to libc calls; the VM dispatches them as
     * registered natives. Each is available without an `extern` declaration,
     * but an explicit user prototype takes precedence. */
    {
        VatrType *u8p = mk_type(&tc, VATR_TYPE_PTR, sizeof(void *), sizeof(void *));
        u8p->elem = type_of_primitive(&tc, VATR_TYPE_U8, 1);
        VatrType *voidp = mk_type(&tc, VATR_TYPE_PTR, sizeof(void *), sizeof(void *));
        VatrType *i32 = type_of_primitive(&tc, VATR_TYPE_I32, 4);
        VatrType *u64 = type_of_primitive(&tc, VATR_TYPE_U64, 8);
        VatrType *vo = type_of_primitive(&tc, VATR_TYPE_VOID, 0);

        VatrType *print_params[1] = {u8p};
        register_builtin(&tc, arena, "__vatr_print", print_params, 1, i32);
        register_builtin(&tc, arena, "puts", print_params, 1, i32);
        VatrType *malloc_params[1] = {u64};
        register_builtin(&tc, arena, "malloc", malloc_params, 1, voidp);
        VatrType *free_params[1] = {voidp};
        register_builtin(&tc, arena, "free", free_params, 1, vo);
    }

    /* pass 4: check bodies */
    for (size_t i = 0; i < items->count; i++) {
        const VatrNode *n = items->items[i];
        if (n->kind == VATR_NODE_FUNC) {
            if (n->u.func.is_extern) continue; /* no body to check */
            VatrFuncSig *sig = find_func(&tc, &n->u.func.name);
            if (sig) check_func_body(&tc, n, sig);
        } else if (n->kind == VATR_NODE_KERNEL) {
            VatrFuncSig *sig = find_func(&tc, &n->u.kernel.name);
            if (sig) check_kernel_body(&tc, n, sig);
        }
    }

    VatrTypeResult res;
    memset(&res, 0, sizeof(res));
    res.arena = arena;
    res.errors = tc.errors;
    res.error_count = tc.error_count;
    res.warnings = tc.warnings;
    res.warning_count = tc.warning_count;
    res.structs = tc.structs;
    res.struct_count = tc.struct_count;
    res.enums = tc.enums;
    res.enum_count = tc.enum_count;
    res.functions = tc.funcs;
    res.function_count = tc.func_count;
    return res;
}

void vatr_type_dump_layout(FILE *out, const VatrTypeResult *res) {
    for (size_t i = 0; i < res->struct_count; i++) {
        const VatrStructDef *d = res->structs[i];
        fprintf(out, "struct \"%.*s\" size=%zu align=%zu\n",
                (int)d->name.length, d->name.start, d->size, d->align);
        for (size_t j = 0; j < d->field_count; j++) {
            const VatrFieldInfo *fi = &d->fields[j];
            fprintf(out, "  field \"%.*s\" offset=%zu size=%zu\n",
                    (int)fi->name.length, fi->name.start, fi->offset,
                    fi->size);
        }
    }
    for (size_t i = 0; i < res->enum_count; i++) {
        const VatrEnumDef *d = res->enums[i];
        fprintf(out, "enum \"%.*s\" size=%zu align=%zu\n",
                (int)d->name.length, d->name.start, d->size, d->align);
        fprintf(out, "  tag offset=0 size=%zu\n", d->tag_size);
        fprintf(out, "  union offset=%zu size=%zu align=%zu\n",
                d->union_offset, d->union_size, d->union_align);
        for (size_t j = 0; j < d->variant_count; j++) {
            const VatrEnumVariantInfo *vi = &d->variants[j];
            fprintf(out, "  variant \"%.*s\" tag=%zu payload_size=%zu\n",
                    (int)vi->name.length, vi->name.start, j,
                    vi->payload_size);
            for (size_t k = 0; k < vi->payload_count; k++) {
                fprintf(out, "    payload[%zu] offset=%zu size=%zu\n", k,
                        vi->payload_offsets[k],
                        vi->payloads[k] ? vi->payloads[k]->size : 0);
            }
        }
    }
}

const char *vatr_type_kind_name(VatrTypeKind kind) {
    switch (kind) {
    case VATR_TYPE_INVALID: return "invalid";
    case VATR_TYPE_VOID: return "void";
    case VATR_TYPE_BOOL: return "bool";
    case VATR_TYPE_I8: return "i8";
    case VATR_TYPE_I16: return "i16";
    case VATR_TYPE_I32: return "i32";
    case VATR_TYPE_I64: return "i64";
    case VATR_TYPE_U8: return "u8";
    case VATR_TYPE_U16: return "u16";
    case VATR_TYPE_U32: return "u32";
    case VATR_TYPE_U64: return "u64";
    case VATR_TYPE_ISIZE: return "isize";
    case VATR_TYPE_USIZE: return "usize";
    case VATR_TYPE_F32: return "f32";
    case VATR_TYPE_F64: return "f64";
    case VATR_TYPE_PTR: return "ptr";
    case VATR_TYPE_ARRAY: return "array";
    case VATR_TYPE_STRUCT: return "struct";
    case VATR_TYPE_ENUM: return "enum";
    default: return "?";
    }
}
