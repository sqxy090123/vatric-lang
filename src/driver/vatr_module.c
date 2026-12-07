#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include "vatr_module.h"

#include "vatr_lexer.h"
#include "vatr_parser.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Loader Loader;
struct Loader {
    VatrArena *arena;
    VatrModule **modules;
    size_t module_count;
    size_t module_cap;
    /* canonical paths currently being loaded (DFS stack) and already loaded */
    char **stack;
    size_t stack_count, stack_cap;
    char **loaded;
    size_t loaded_count, loaded_cap;
    VatrError *errors;
    size_t error_count, error_cap;
    int failed;
};

static void err_put(Loader *L, VatrErrorKind kind, uint32_t line, uint32_t col,
                    const char *fmt, ...) {
    if (L->error_count == L->error_cap) {
        size_t nc = L->error_cap ? L->error_cap * 2 : 16;
        VatrError *na = (VatrError *)vatr_arena_alloc(
            L->arena, nc * sizeof(VatrError));
        if (na && L->error_count) {
            memcpy(na, L->errors, L->error_count * sizeof(VatrError));
        }
        L->errors = na;
        L->error_cap = nc;
    }
    VatrError *e = &L->errors[L->error_count++];
    e->kind = kind;
    e->line = line;
    e->col = col;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->message, sizeof(e->message), fmt, ap);
    va_end(ap);
}

static char *arena_strdup(VatrArena *arena, const char *s) {
    size_t n = strlen(s);
    char *d = (char *)vatr_arena_alloc(arena, n + 1);
    if (!d) return NULL;
    memcpy(d, s, n + 1);
    return d;
}

static char *read_whole(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long size = ftell(f);
    if (size < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)size + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, (size_t)size, f);
    fclose(f);
    buf[n] = '\0';
    *out_len = n;
    return buf;
}

static const char *dir_of(const char *path, char *buf, size_t cap) {
    const char *slash = strrchr(path, '/');
    if (!slash) return ".";
    size_t n = (size_t)(slash - path);
    if (n >= cap) n = cap - 1;
    memcpy(buf, path, n);
    buf[n] = '\0';
    return buf;
}

static VatrModule *find_loaded(Loader *L, const char *canon) {
    for (size_t i = 0; i < L->module_count; i++) {
        if (strcmp(L->modules[i]->canon_path, canon) == 0)
            return L->modules[i];
    }
    return NULL;
}

static int in_stack(Loader *L, const char *canon) {
    for (size_t i = 0; i < L->stack_count; i++)
        if (strcmp(L->stack[i], canon) == 0) return 1;
    return 0;
}

static void push_str(char ***arr, size_t *n, size_t *cap, VatrArena *a,
                     const char *s) {
    if (*n == *cap) {
        size_t nc = *cap ? *cap * 2 : 8;
        char **na = (char **)vatr_arena_alloc(a, nc * sizeof(char *));
        if (na && *n) memcpy(na, *arr, *n * sizeof(char *));
        *arr = na;
        *cap = nc;
    }
    (*arr)[(*n)++] = arena_strdup(a, s);
}

/* Append a parsed program's items into `dst`. */
static void append_items(VatrArena *a, VatrNodeList *dst, VatrNode *prog) {
    for (size_t i = 0; i < prog->u.program.items.count; i++)
        vatr_node_list_push(a, dst, prog->u.program.items.items[i]);
}

/* Load `path` (already resolved to an absolute-ish path) as a module with the
 * given mangle prefix and alias (empty alias => merge into root, no mangling). */
static void load_one(Loader *L, const char *path, const char *prefix,
                     VatrToken alias, int is_root);

static void load_deps(Loader *L, VatrModule *m) {
    const VatrNode *prog = m->program;
    for (size_t i = 0; i < prog->u.program.items.count; i++) {
        const VatrNode *it = prog->u.program.items.items[i];
        if (it->kind != VATR_NODE_USE) continue;
        if (it->u.use.is_builtin) continue; /* `use <stdio>;` no-op */
        if (it->u.use.path.kind != VATR_TOK_STRING) {
            err_put(L, VATR_ERR_PARSE, it->line, it->col,
                    "use: expected a string module path");
            continue;
        }
        char dir[PATH_MAX];
        dir_of(m->canon_path, dir, sizeof(dir));
        char joined[PATH_MAX];
        size_t dl = strlen(dir);
        size_t pl = it->u.use.path.str_length;
        if (dl + 1 + pl + 1 > sizeof(joined)) continue;
        memcpy(joined, dir, dl);
        joined[dl] = '/';
        memcpy(joined + dl + 1, it->u.use.path.str_value, pl);
        joined[dl + 1 + pl] = '\0';
        char canon[PATH_MAX];
        if (!realpath(joined, canon)) {
            err_put(L, VATR_ERR_IO_OPEN_FAILED, it->line, it->col,
                    "use: cannot open module '%s'", joined);
            continue;
        }
        /* circular import? */
        if (in_stack(L, canon)) {
            err_put(L, VATR_ERR_PARSE, it->line, it->col,
                    "circular use: '%s' is already being loaded", canon);
            L->failed = 1;
            continue;
        }
        VatrModule *existing = find_loaded(L, canon);
        if (existing) {
            /* duplicate import: only allow if the alias matches */
            if ((existing->alias.length != it->u.use.alias.length) ||
                (existing->alias.length &&
                 memcmp(existing->alias.start, it->u.use.alias.start,
                        existing->alias.length) != 0)) {
                err_put(L, VATR_ERR_PARSE, it->line, it->col,
                        "module '%s' imported with conflicting aliases", canon);
                L->failed = 1;
            }
            continue;
        }
        char *new_prefix = NULL;
        if (it->u.use.alias.length > 0) {
            size_t plen = it->u.use.alias.length;
            size_t tot = plen + 1 /* $ */ + 1;
            new_prefix = (char *)vatr_arena_alloc(L->arena, tot);
            if (new_prefix) {
                memcpy(new_prefix, it->u.use.alias.start, plen);
                new_prefix[plen] = '$';
                new_prefix[plen + 1] = '\0';
            }
        } else {
            new_prefix = (char *)arena_strdup(L->arena, "");
        }
        load_one(L, canon, new_prefix, it->u.use.alias, 0);
    }
}

static void load_one(Loader *L, const char *path, const char *prefix,
                     VatrToken alias, int is_root) {
    size_t len = 0;
    char *src = read_whole(path, &len);
    if (!src) {
        err_put(L, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                "cannot open module '%s'", path);
        L->failed = 1;
        return;
    }
    /* Token `start`/`str_value` pointers reference the source buffer, which
     * must outlive the parsed AST, so copy it into the arena first. Copy by
     * the actual read length `len`, NOT strlen: a source with an embedded NUL
     * byte would make arena_strdup stop early, leaving the lexer's [start,len)
     * span pointing past a shorter arena buffer (out-of-bounds read). The
     * lexer validates raw bytes, so it will reject the NUL cleanly. */
    char *src_arena = (char *)vatr_arena_alloc(L->arena, len + 1);
    if (src_arena) {
        memcpy(src_arena, src, len);
        src_arena[len] = '\0';
    }
    free(src);
    if (!src_arena) {
        err_put(L, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                "out of memory loading '%s'", path);
        L->failed = 1;
        return;
    }
    VatrLexResult lex = vatr_lex(src_arena, len, L->arena);
    for (size_t i = 0; i < lex.error_count; i++)
        err_put(L, lex.errors[i].kind, lex.errors[i].line, lex.errors[i].col,
                "%s", lex.errors[i].message);
    if (lex.error_count > 0) { L->failed = 1; return; }

    VatrParseResult par = vatr_parse(lex.tokens, lex.token_count, L->arena);
    for (size_t i = 0; i < par.error_count; i++)
        err_put(L, par.errors[i].kind, par.errors[i].line, par.errors[i].col,
                "%s", par.errors[i].message);
    if (par.error_count > 0 || !par.program) { L->failed = 1; return; }

    if (L->module_count == L->module_cap) {
        size_t nc = L->module_cap ? L->module_cap * 2 : 8;
        VatrModule **na = (VatrModule **)vatr_arena_alloc(
            L->arena, nc * sizeof(VatrModule *));
        if (na && L->module_count)
            memcpy(na, L->modules, L->module_count * sizeof(VatrModule *));
        L->modules = na;
        L->module_cap = nc;
    }
    VatrModule *m = (VatrModule *)vatr_arena_calloc(L->arena, 1, sizeof(VatrModule));
    m->canon_path = arena_strdup(L->arena, path);
    m->prefix = (char *)prefix;
    m->alias = alias;
    m->program = par.program;
    m->is_root = is_root;
    L->modules[L->module_count++] = m;

    push_str(&L->stack, &L->stack_count, &L->stack_cap, L->arena, path);
    load_deps(L, m);
    L->stack_count--;
    push_str(&L->loaded, &L->loaded_count, &L->loaded_cap, L->arena, path);
}

static int is_private(VatrAccess a) { return a == VATR_ACCESS_PRIVATE; }

/* Mangle `name` with `prefix`; returns a new token (arena) or the original. */
static VatrToken mangle_name(VatrArena *a, const char *prefix,
                             const VatrToken *name) {
    if (!prefix || prefix[0] == '\0') return *name;
    size_t pl = strlen(prefix), nl = name->length;
    char *buf = (char *)vatr_arena_alloc(a, pl + nl + 1);
    if (!buf) return *name;
    memcpy(buf, prefix, pl);
    memcpy(buf + pl, name->start, nl);
    buf[pl + nl] = '\0';
    VatrToken t = *name;
    t.start = buf;
    t.length = (uint32_t)(pl + nl);
    t.str_value = NULL;
    t.str_length = 0;
    return t;
}

/* --- recursive symbol mangling ----------------------------------------- */

/* Does `name` appear in `own` (the module's own top-level names)? */
static int own_has(const VatrToken *own, size_t n, const VatrToken *name) {
    for (size_t i = 0; i < n; i++)
        if (own[i].length == name->length &&
            (name->length == 0 || memcmp(own[i].start, name->start,
                                         name->length) == 0))
            return 1;
    return 0;
}

/* Mangle `name` with `prefix` if it is one of the module's own symbols. */
static VatrToken rename_own(VatrArena *a, const VatrToken *own, size_t n,
                            const char *prefix, const VatrToken *name) {
    if (!own_has(own, n, name)) return *name;
    return mangle_name(a, prefix, name);
}

/* Recursively walk a node tree and rename every reference to the module's own
 * symbols (struct/enum types, enum constructor prefixes, called functions). */
static void mangle_walk(VatrArena *a, const VatrToken *own, size_t n,
                        const char *prefix, VatrNode *node) {
    if (!node) return;
    switch (node->kind) {
    case VATR_NODE_PROGRAM:
        for (size_t i = 0; i < node->u.program.items.count; i++)
            mangle_walk(a, own, n, prefix, node->u.program.items.items[i]);
        break;
    case VATR_NODE_FUNC:
        node->u.func.name = rename_own(a, own, n, prefix, &node->u.func.name);
        for (size_t i = 0; i < node->u.func.params.count; i++)
            mangle_walk(a, own, n, prefix, node->u.func.params.items[i]);
        mangle_walk(a, own, n, prefix, node->u.func.ret_type);
        mangle_walk(a, own, n, prefix, node->u.func.body);
        break;
    case VATR_NODE_KERNEL:
        node->u.kernel.name = rename_own(a, own, n, prefix, &node->u.kernel.name);
        for (size_t i = 0; i < node->u.kernel.params.count; i++)
            mangle_walk(a, own, n, prefix, node->u.kernel.params.items[i]);
        mangle_walk(a, own, n, prefix, node->u.kernel.body);
        break;
    case VATR_NODE_STRUCT:
        node->u.strukt.name = rename_own(a, own, n, prefix, &node->u.strukt.name);
        for (size_t i = 0; i < node->u.strukt.fields.count; i++)
            mangle_walk(a, own, n, prefix, node->u.strukt.fields.items[i]);
        break;
    case VATR_NODE_ENUM_DECL:
        node->u.enum_decl.name =
            rename_own(a, own, n, prefix, &node->u.enum_decl.name);
        for (size_t i = 0; i < node->u.enum_decl.variants.count; i++)
            mangle_walk(a, own, n, prefix, node->u.enum_decl.variants.items[i]);
        break;
    case VATR_NODE_ENUM_VARIANT:
        for (size_t i = 0; i < node->u.enum_variant.payloads.count; i++)
            mangle_walk(a, own, n, prefix, node->u.enum_variant.payloads.items[i]);
        break;
    case VATR_NODE_STRUCT_FIELD:
        node->u.struct_field.name =
            rename_own(a, own, n, prefix, &node->u.struct_field.name);
        mangle_walk(a, own, n, prefix, node->u.struct_field.type);
        break;
    case VATR_NODE_PARAM:
        mangle_walk(a, own, n, prefix, node->u.param.type);
        break;
    case VATR_NODE_TYPE_IDENT:
        node->u.type_ident.name =
            rename_own(a, own, n, prefix, &node->u.type_ident.name);
        break;
    case VATR_NODE_TYPE_PTR:
        mangle_walk(a, own, n, prefix, node->u.type_ptr.pointee);
        break;
    case VATR_NODE_TYPE_ARRAY:
        mangle_walk(a, own, n, prefix, node->u.type_array.elem);
        mangle_walk(a, own, n, prefix, node->u.type_array.size);
        break;
    case VATR_NODE_LET:
        mangle_walk(a, own, n, prefix, node->u.let.type);
        mangle_walk(a, own, n, prefix, node->u.let.init);
        break;
    case VATR_NODE_IF:
        mangle_walk(a, own, n, prefix, node->u.if_stmt.cond);
        mangle_walk(a, own, n, prefix, node->u.if_stmt.then_body);
        mangle_walk(a, own, n, prefix, node->u.if_stmt.else_body);
        break;
    case VATR_NODE_WHILE:
        mangle_walk(a, own, n, prefix, node->u.while_stmt.cond);
        mangle_walk(a, own, n, prefix, node->u.while_stmt.body);
        break;
    case VATR_NODE_FOR:
        mangle_walk(a, own, n, prefix, node->u.for_stmt.init);
        mangle_walk(a, own, n, prefix, node->u.for_stmt.cond);
        mangle_walk(a, own, n, prefix, node->u.for_stmt.step);
        mangle_walk(a, own, n, prefix, node->u.for_stmt.body);
        break;
    case VATR_NODE_RETURN:
        mangle_walk(a, own, n, prefix, node->u.ret.value);
        break;
    case VATR_NODE_PARALLEL_FOR:
        mangle_walk(a, own, n, prefix, node->u.parallel_for.start);
        mangle_walk(a, own, n, prefix, node->u.parallel_for.end);
        mangle_walk(a, own, n, prefix, node->u.parallel_for.body);
        break;
    case VATR_NODE_BLOCK:
        for (size_t i = 0; i < node->u.block.stmts.count; i++)
            mangle_walk(a, own, n, prefix, node->u.block.stmts.items[i]);
        break;
    case VATR_NODE_EXPR_STMT:
        mangle_walk(a, own, n, prefix, node->u.expr_stmt.expr);
        break;
    case VATR_NODE_MATCH:
        mangle_walk(a, own, n, prefix, node->u.match.subject);
        for (size_t i = 0; i < node->u.match.arms.count; i++)
            mangle_walk(a, own, n, prefix, node->u.match.arms.items[i]);
        break;
    case VATR_NODE_MATCH_ARM:
        if (!node->u.match_arm.is_wildcard) {
            node->u.match_arm.enum_name =
                rename_own(a, own, n, prefix, &node->u.match_arm.enum_name);
        }
        for (size_t i = 0; i < node->u.match_arm.bindings.count; i++)
            mangle_walk(a, own, n, prefix, node->u.match_arm.bindings.items[i]);
        mangle_walk(a, own, n, prefix, node->u.match_arm.body);
        break;
    case VATR_NODE_BINARY:
        mangle_walk(a, own, n, prefix, node->u.binary.lhs);
        mangle_walk(a, own, n, prefix, node->u.binary.rhs);
        break;
    case VATR_NODE_UNARY:
        mangle_walk(a, own, n, prefix, node->u.unary.operand);
        break;
    case VATR_NODE_CALL:
        /* a called function that is the module's own symbol gets mangled */
        if (node->u.call.callee->kind == VATR_NODE_IDENT) {
            node->u.call.callee->u.ident.name =
                rename_own(a, own, n, prefix, &node->u.call.callee->u.ident.name);
        }
        mangle_walk(a, own, n, prefix, node->u.call.callee);
        for (size_t i = 0; i < node->u.call.args.count; i++)
            mangle_walk(a, own, n, prefix, node->u.call.args.items[i]);
        break;
    case VATR_NODE_ENUM_CTOR:
        node->u.enum_ctor.enum_name =
            rename_own(a, own, n, prefix, &node->u.enum_ctor.enum_name);
        for (size_t i = 0; i < node->u.enum_ctor.args.count; i++)
            mangle_walk(a, own, n, prefix, node->u.enum_ctor.args.items[i]);
        break;
    case VATR_NODE_SCOPED_REF:
        /* `OwnEnum::Variant` -- mangle the enum prefix if it is our own enum;
         * `module::...` (import alias) is left untouched. */
        if (node->u.scoped_ref.prefix.count >= 1) {
            VatrNode *p0 = node->u.scoped_ref.prefix.items[0];
            if (p0->kind == VATR_NODE_IDENT) {
                p0->u.ident.name =
                    rename_own(a, own, n, prefix, &p0->u.ident.name);
            }
        }
        for (size_t i = 0; i < node->u.scoped_ref.args.count; i++)
            mangle_walk(a, own, n, prefix, node->u.scoped_ref.args.items[i]);
        break;
    case VATR_NODE_FIELD:
        mangle_walk(a, own, n, prefix, node->u.field.base);
        break;
    case VATR_NODE_INDEX:
        mangle_walk(a, own, n, prefix, node->u.index.base);
        mangle_walk(a, own, n, prefix, node->u.index.index);
        break;
    case VATR_NODE_SPAWN:
        mangle_walk(a, own, n, prefix, node->u.spawn.call);
        break;
    case VATR_NODE_SYNC:
        mangle_walk(a, own, n, prefix, node->u.sync.handle);
        break;
    /* literals, identifiers, use: no child nodes to rewrite */
    default:
        break;
    }
}

/* Rewrite a module's top-level item names and every internal reference to
 * them with the module's mangle prefix. */
static void mangle_module(VatrArena *a, VatrModule *m) {
    if (!m->prefix || m->prefix[0] == '\0') return;
    size_t n = m->program->u.program.items.count;
    VatrToken *own = (VatrToken *)vatr_arena_alloc(a, n * sizeof(VatrToken));
    if (!own) return;
    size_t own_count = 0;
    for (size_t i = 0; i < n; i++) {
        VatrNode *it = m->program->u.program.items.items[i];
        switch (it->kind) {
        case VATR_NODE_FUNC: own[own_count++] = it->u.func.name; break;
        case VATR_NODE_KERNEL: own[own_count++] = it->u.kernel.name; break;
        case VATR_NODE_STRUCT: own[own_count++] = it->u.strukt.name; break;
        case VATR_NODE_ENUM_DECL: own[own_count++] = it->u.enum_decl.name; break;
        default: break;
        }
    }
    mangle_walk(a, own, own_count, m->prefix, m->program);
}

/* Build the registry entry (exports) for one aliased module. */
static void build_registry(VatrArena *a, VatrModule *m,
                           VatrModuleRegistry *reg) {
    if (m->is_root || !m->prefix || m->prefix[0] == '\0') return;
    if (reg->count == 0 && !reg->entries) {
        reg->entries = (VatrModuleEntry *)vatr_arena_alloc(
            a, (reg->count + 1) * sizeof(VatrModuleEntry));
    } else {
        VatrModuleEntry *ne = (VatrModuleEntry *)vatr_arena_alloc(
            a, (reg->count + 1) * sizeof(VatrModuleEntry));
        if (ne && reg->count) memcpy(ne, reg->entries, reg->count * sizeof(VatrModuleEntry));
        reg->entries = ne;
    }
    VatrModuleEntry *e = &reg->entries[reg->count++];
    e->alias = m->alias;
    e->prefix = m->prefix;
    e->exports.funcs = NULL; e->exports.n_funcs = 0;
    e->exports.enums = NULL; e->exports.n_enums = 0;
    e->exports.structs = NULL; e->exports.n_structs = 0;
    for (size_t i = 0; i < m->program->u.program.items.count; i++) {
        VatrNode *it = m->program->u.program.items.items[i];
        switch (it->kind) {
        case VATR_NODE_FUNC:
            if (!is_private(it->u.func.access)) {
                VatrToken *na = (VatrToken *)vatr_arena_alloc(
                    a, (e->exports.n_funcs + 1) * sizeof(VatrToken));
                if (na && e->exports.n_funcs) memcpy(na, e->exports.funcs, e->exports.n_funcs * sizeof(VatrToken));
                e->exports.funcs = na;
                e->exports.funcs[e->exports.n_funcs++] = it->u.func.name;
            }
            break;
        case VATR_NODE_KERNEL:
            if (!is_private(it->u.kernel.access)) {
                VatrToken *na = (VatrToken *)vatr_arena_alloc(
                    a, (e->exports.n_funcs + 1) * sizeof(VatrToken));
                if (na && e->exports.n_funcs) memcpy(na, e->exports.funcs, e->exports.n_funcs * sizeof(VatrToken));
                e->exports.funcs = na;
                e->exports.funcs[e->exports.n_funcs++] = it->u.kernel.name;
            }
            break;
        case VATR_NODE_ENUM_DECL:
            {
                VatrToken *na = (VatrToken *)vatr_arena_alloc(
                    a, (e->exports.n_enums + 1) * sizeof(VatrToken));
                if (na && e->exports.n_enums) memcpy(na, e->exports.enums, e->exports.n_enums * sizeof(VatrToken));
                e->exports.enums = na;
                e->exports.enums[e->exports.n_enums++] = it->u.enum_decl.name;
            }
            break;
        case VATR_NODE_STRUCT:
            {
                VatrToken *na = (VatrToken *)vatr_arena_alloc(
                    a, (e->exports.n_structs + 1) * sizeof(VatrToken));
                if (na && e->exports.n_structs) memcpy(na, e->exports.structs, e->exports.n_structs * sizeof(VatrToken));
                e->exports.structs = na;
                e->exports.structs[e->exports.n_structs++] = it->u.strukt.name;
            }
            break;
        default: break;
        }
    }
}

VatrModuleGraph vatr_module_load(const char *entry_path, VatrArena *arena) {
    VatrModuleGraph g;
    memset(&g, 0, sizeof(g));
    g.arena = arena;

    char canon[PATH_MAX];
    if (!realpath(entry_path, canon)) {
        g.errors = (VatrError *)vatr_arena_alloc(arena, sizeof(VatrError));
        g.error_count = 1;
        g.error_cap = 1;
        VatrError *e = &g.errors[0];
        e->kind = VATR_ERR_IO_OPEN_FAILED;
        e->line = 0; e->col = 0;
        snprintf(e->message, sizeof(e->message),
                 "cannot open file '%s'", entry_path);
        return g;
    }

    Loader L;
    memset(&L, 0, sizeof(L));
    L.arena = arena;

    VatrToken root_alias;
    memset(&root_alias, 0, sizeof(root_alias));
    load_one(&L, canon, "", root_alias, 1);

    g.errors = L.errors;
    g.error_count = L.error_count;
    g.error_cap = L.error_cap;

    if (g.error_count > 0) return g;

    /* Build the registry from aliased modules BEFORE mangling, so exported
     * names are recorded in their source (unmangled) form; the checker uses
     * them to verify `alias::name` and then mangles the call target itself. */
    for (size_t i = 0; i < L.module_count; i++)
        build_registry(arena, L.modules[i], &g.registry);

    /* Mangle every non-root module's item names. */
    for (size_t i = 0; i < L.module_count; i++) mangle_module(arena, L.modules[i]);

    /* Merge: root items first, then dependency items (already mangled). */
    VatrNode *merged = vatr_node_new(arena, VATR_NODE_PROGRAM, 0, 0);
    if (merged) {
        for (size_t i = 0; i < L.module_count; i++)
            append_items(arena, &merged->u.program.items, L.modules[i]->program);
        g.merged_program = merged;
    }
    g.modules = L.modules;
    g.module_count = L.module_count;
    return g;
}
